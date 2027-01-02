#include <AgentEngine/Core/Async/ThreadPool.h>
#include <AgentEngine/Core/Logging/Log.h>
#include <AgentEngine/Interop/QuickJS/Host.h>
#include <AgentEngine/Interop/Registry.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

AgentEngine::RegistrationResult RegisterAgentTsFixtureTS(AgentEngine::Interop::Registry&);

namespace
{
    std::string ReadFile(const char* Path)
    {
        std::ifstream Stream(Path, std::ios::binary);
        if (!Stream)
            throw std::runtime_error(std::string("Failed to read ") + Path);
        std::ostringstream Contents;
        Contents << Stream.rdbuf();
        return Contents.str();
    }

    int Fail(const std::string& Message)
    {
        std::cerr << "QuickJS Interop acceptance failed: " << Message << '\n';
        return 1;
    }

    bool Require(bool Condition, std::string& Error, const std::string& Message)
    {
        if (Condition)
            return true;
        Error = Message;
        return false;
    }

    bool MountFixture(AgentEngine::Interop::QuickJS::Host& Host, const char* Name)
    {
        AgentEngine::Interop::Registry Source;
        if (auto Status = RegisterAgentTsFixtureTS(Source); !Status)
        {
            std::cerr << "QuickJS fixture registration failed: " << Status.error() << '\n';
            return false;
        }
        return Host.MountModule(Name, std::move(Source));
    }

    bool WaitForGlobalString(AgentEngine::Interop::QuickJS::Host& Host, const char* Name,
                             std::string& Value, int TimeoutMs = 15000)
    {
        const auto Deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(TimeoutMs);
        for (;;)
        {
            bool bFound = false;
            Value = Host.ReadGlobalString(Name, &bFound);
            if (bFound)
                return true;
            if (Host.HasError() || std::chrono::steady_clock::now() >= Deadline)
                return false;
            Host.Pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    bool RunLoaderTests(std::string& Error)
    {
        using namespace AgentEngine::Interop;
        QuickJS::Host Host;
        if (!Require(Host.RegisterVirtualModule("app/util.mjs",
                                                "export const value = 42; export function twice(x) { return x * 2; }"),
                     Error, "register virtual module"))
            return false;
        if (!Require(!Host.RegisterVirtualModule("../escape.mjs", "export const value = 1;"), Error,
                     "reject traversal virtual module name"))
            return false;

        const char* Main = R"JS(
import { value, twice } from './util.mjs';
import { value as again } from '../app/util.mjs';
globalThis.__vfs = String(value + again + twice(3));
)JS";
        if (!Require(Host.ExecuteModule(Main, "app/main.mjs"), Error,
                     "execute virtual relative import: " + Host.LastError()))
            return false;
        if (!Require(Host.ReadGlobalString("__vfs") == "90", Error, "virtual module result"))
            return false;
        if (!Require(!Host.ExecuteModule("import './../../secret.mjs';", "app/main.mjs"), Error,
                     "reject traversal import"))
            return false;
        if (!Require(Host.HasError(), Error, "traversal import records an error"))
            return false;

        const auto Root = std::filesystem::temp_directory_path() /
            ("agentengine-quickjs-" + std::to_string(
                std::chrono::steady_clock::now().time_since_epoch().count()));
        std::error_code ErrorCode;
        std::filesystem::create_directories(Root / "disk", ErrorCode);
        if (!Require(!ErrorCode, Error, "create temporary search root"))
            return false;
        {
            std::ofstream File(Root / "disk" / "util.mjs", std::ios::binary);
            File << "export const fileValue = 7;\n";
        }
        if (!Require(Host.AddSearchRoot(Root.string()), Error, "add search root"))
            return false;
        if (!Require(Host.ExecuteModule(
                         "import { fileValue } from './util.mjs'; globalThis.__file = String(fileValue);",
                         "disk/main.mjs"),
                     Error, "execute file-backed import: " + Host.LastError()))
            return false;
        if (!Require(Host.ReadGlobalString("__file") == "7", Error, "file module result"))
            return false;
        std::filesystem::remove_all(Root, ErrorCode);

        QuickJS::Host PriorityHost;
        if (!Require(PriorityHost.RegisterVirtualModule("AgentTsFixture",
                                                        "export const virtualOnly = true;"),
                     Error, "register shadowed virtual module"))
            return false;
        if (!Require(MountFixture(PriorityHost, "AgentTsFixture"), Error,
                     "mount native module over virtual name: " + PriorityHost.LastError()))
            return false;
        if (!Require(PriorityHost.ExecuteModule(
                         "import { TsFixture } from 'AgentTsFixture'; globalThis.__priority = typeof TsFixture;",
                         "priority.mjs"),
                     Error, "native module has priority: " + PriorityHost.LastError()))
            return false;
        if (!Require(PriorityHost.ReadGlobalString("__priority") == "object", Error,
                     "native module wins over virtual module"))
            return false;
        return true;
    }

    bool RunStaticGetterMountTests(std::string& Error)
    {
        using namespace AgentEngine;
        using namespace AgentEngine::Interop;
        static int GetterCalls = 0;
        Registry Source;
        StaticValue Entry;
        Entry.Name = "Demo.configValue";
        Entry.NativeName = "configValue";
        Entry.Type = typeid(int);
        Entry.ReadOnly = true;
        Entry.Get = [](const Registry&) -> std::any {
            ++GetterCalls;
            throw AgentEngine::Interop::Error("TEST_FAILURE", "static getter boom");
        };
        if (auto Status = Source.AddStaticValue(std::move(Entry)); !Status)
        {
            Error = "register throwing static getter: " + Status.error();
            return false;
        }
        QuickJS::Host Host;
        if (!Require(Host.MountModule("ThrowingStatic", std::move(Source)), Error,
                     "mount module with throwing static getter: " + Host.LastError()))
            return false;
        if (!Require(GetterCalls == 0, Error, "mount must not invoke static getters"))
            return false;
        if (!Require(Host.ExecuteModule(
                         "globalThis.__hasStatic = Object.prototype.hasOwnProperty.call("
                         "ThrowingStatic.Demo, 'configValue');",
                         "static-getter-check.mjs"),
                     Error, "check mounted static property: " + Host.LastError()))
            return false;
        if (!Require(Host.ReadGlobalBool("__hasStatic") && GetterCalls == 0, Error,
                     "static getter remains lazy after mount"))
            return false;
        if (!Require(Host.ExecuteModule(
                         "try { void ThrowingStatic.Demo.configValue; globalThis.__caughtStatic = false; } "
                         "catch (error) { globalThis.__caughtStatic = error.message === 'static getter boom'; }",
                         "static-getter-access.mjs"),
                     Error, "access throwing static getter: " + Host.LastError()))
            return false;
        if (!Require(Host.ReadGlobalBool("__caughtStatic") && GetterCalls == 1, Error,
                     "static getter runs only when explicitly read"))
            return false;
        return true;
    }

    bool RunConsoleTests(std::string& Error)
    {
        using namespace AgentEngine;
        using namespace AgentEngine::Interop::QuickJS;
        HostOptions Options;
        Options.Logger = std::make_shared<FLogger>();
        Options.Logger->ClearSinks();
        Options.Logger->SetMinimumLevel(ELogLevel::Debug);
        std::vector<FLogRecord> Records;
        Options.LogSink = [&](const FLogRecord& Record) { Records.push_back(Record); };
        Host Host(Options);
        if (!Require(Host.ExecuteModule(
                         "console.debug('d', 1); console.log('l'); console.info('i'); "
                         "console.warn('w'); console.error('e');",
                         "console.mjs"),
                     Error, "execute console calls: " + Host.LastError()))
            return false;
        if (!Require(Records.size() == 5, Error, "console dispatches five records"))
            return false;
        const ELogLevel ExpectedLevels[] = {ELogLevel::Debug, ELogLevel::Info, ELogLevel::Info,
                                            ELogLevel::Warn, ELogLevel::Error};
        const char* ExpectedMessages[] = {"d 1", "l", "i", "w", "e"};
        for (std::size_t Index = 0; Index < Records.size(); ++Index)
        {
            if (!Require(Records[Index].Level == ExpectedLevels[Index], Error,
                         "console level mapping"))
                return false;
            if (!Require(Records[Index].Category == "console", Error, "console category"))
                return false;
            if (!Require(Records[Index].Message == ExpectedMessages[Index], Error,
                         "console message formatting"))
                return false;
        }
        return true;
    }

    bool RunTimerTests(std::string& Error)
    {
        using namespace AgentEngine::Interop::QuickJS;
        Host TimerHost;
        const char* Timers = R"JS(
globalThis.__timerLog = '';
const cancelled = setTimeout(() => { globalThis.__timerLog += 'X'; }, 0);
clearTimeout(cancelled);
setTimeout(() => { globalThis.__timerLog += 'A'; }, 0);
setTimeout((left, right) => { globalThis.__timerArgs = String(left + right); }, 0, 2, 3);
let count = 0;
const interval = setInterval(() => {
    count += 1;
    if (count === 3) {
        clearInterval(interval);
        globalThis.__timerLog += 'I' + count;
    }
}, 0);
)JS";
        if (!Require(TimerHost.ExecuteModule(Timers, "timers.mjs"), Error,
                     "execute timer module: " + TimerHost.LastError()))
            return false;
        TimerHost.Pump();
        if (!Require(TimerHost.ReadGlobalString("__timerLog") == "AI3", Error,
                     "timeout/interval/clearTimeout semantics"))
            return false;
        if (!Require(TimerHost.ReadGlobalString("__timerArgs") == "5", Error,
                     "timer callback arguments"))
            return false;

        Host DelayHost;
        if (!Require(DelayHost.ExecuteModule(
                         "globalThis.__long = setTimeout(() => {}, 10000);", "delay.mjs"),
                     Error, "schedule long timer"))
            return false;
        const auto Delay = DelayHost.NextTimerDelay();
        if (!Require(Delay.has_value() && Delay->count() > 0, Error, "NextTimerDelay reports pending timer"))
            return false;
        if (!Require(DelayHost.ExecuteModule("clearTimeout(globalThis.__long);", "clear-delay.mjs"),
                     Error, "clear long timer"))
            return false;
        if (!Require(!DelayHost.NextTimerDelay().has_value(), Error, "cleared timer leaves no delay"))
            return false;

        Host ErrorHost;
        if (!Require(!ErrorHost.ExecuteModule(
                         "setTimeout(() => { throw new Error('timer boom'); }, 0);", "timer-error.mjs"),
                     Error, "timer exception should fail module execution"))
            return false;
        if (!Require(ErrorHost.LastError().find("timer boom") != std::string::npos, Error,
                     "timer exception is reported"))
            return false;
        return true;
    }

    bool RunResetTests(std::string& Error)
    {
        using namespace AgentEngine::Interop::QuickJS;
        Host Host;
        if (!Require(MountFixture(Host, "AgentTsFixture"), Error,
                     "mount fixture: " + Host.LastError()))
            return false;
        if (!Require(MountFixture(Host, "SecondFixture"), Error,
                     "mount second fixture: " + Host.LastError()))
            return false;
        if (!Require(Host.RegisterVirtualModule("reset/util.mjs", "export const value = 3;"), Error,
                     "register virtual module before reset"))
            return false;
        if (!Require(Host.ExecuteModule(
                         "import { TsFixture as A } from 'AgentTsFixture'; "
                         "import { TsFixture as B } from 'SecondFixture'; "
                         "globalThis.__before = String(typeof A + ',' + typeof B); "
                         "setTimeout(() => { globalThis.__timerFired = true; }, 10000);",
                         "reset-before.mjs"),
                     Error, "execute before reset: " + Host.LastError()))
            return false;
        if (!Require(Host.ReadGlobalString("__before") == "object,object", Error,
                     "same host mounts multiple modules"))
            return false;
        if (!Require(Host.ExecuteModule(
                         "import { TsFixture } from 'AgentTsFixture'; "
                         "globalThis.__oldPending = TsFixture.WaitAsync(100).catch(() => { "
                         "globalThis.__oldRejected = true; });",
                         "reset-pending.mjs"),
                     Error, "execute pending async before reset: " + Host.LastError()))
            return false;
        if (!Require(Host.ExecuteModule(
                         "import { TsFixture } from 'AgentTsFixture'; "
                         "const source = new TsFixture.CancellationSource(); "
                         "globalThis.__cancelPending = TsFixture.WaitForCancel(source.token).catch(() => {});",
                         "reset-cancel.mjs"),
                     Error, "execute cancellable async before reset: " + Host.LastError()))
            return false;
        const auto ResetStart = std::chrono::steady_clock::now();
        if (!Require(Host.Reset(), Error, "reset host: " + Host.LastError()))
            return false;
        if (!Require(std::chrono::steady_clock::now() - ResetStart < std::chrono::seconds(1), Error,
                     "reset cancels bridged async instead of waiting for the worker"))
            return false;
        if (!Require(Host.ExecuteModule("globalThis.__newSession = true;", "reset-new.mjs"), Error,
                     "execute after reset: " + Host.LastError()))
            return false;
        bool bOldRejected = false;
        (void)Host.ReadGlobalString("__oldRejected", &bOldRejected);
        if (!Require(!bOldRejected, Error, "reset must not run old-session microtasks"))
            return false;
        bool bFound = true;
        (void)Host.ReadGlobalString("__before", &bFound);
        if (!Require(!bFound, Error, "reset clears global state"))
            return false;
        if (!Require(!Host.NextTimerDelay().has_value(), Error, "reset clears timers"))
            return false;
        const bool bExecutedAfterReset = Host.ExecuteModule(
            "import { TsFixture } from 'AgentTsFixture'; "
            "import { value } from './util.mjs'; "
            "globalThis.__resetAsync = String(await TsFixture.ComputeAsync(21) + value);",
            "reset/main.mjs");
        if (!Require(bExecutedAfterReset, Error, "execute after reset: " + Host.LastError()))
            return false;
        std::string ResetValue;
        if (!Require(WaitForGlobalString(Host, "__resetAsync", ResetValue), Error,
                     "reset async result timeout: " + Host.LastError()))
            return false;
        if (!Require(ResetValue == "45", Error, "reset remounts native and virtual modules"))
            return false;
        return true;
    }

    bool RunMultiHostTests(std::string& Error)
    {
        using namespace AgentEngine::Interop::QuickJS;
        Host HostB;
        if (!Require(MountFixture(HostB, "ModuleB"), Error, "mount host B: " + HostB.LastError()))
            return false;
        {
            Host HostA;
            if (!Require(MountFixture(HostA, "ModuleA"), Error, "mount host A: " + HostA.LastError()))
                return false;
            if (!Require(HostA.ExecuteModule(
                             "import { TsFixture } from 'ModuleA'; await TsFixture.WaitAsync(20); "
                             "globalThis.__done = true;",
                             "a.mjs"),
                         Error, "host A async module: " + HostA.LastError()))
                return false;
            if (!Require(HostB.ExecuteModule(
                             "import { TsFixture } from 'ModuleB'; await TsFixture.WaitAsync(20); "
                             "globalThis.__done = true;",
                             "b.mjs"),
                         Error, "host B async module: " + HostB.LastError()))
                return false;
            const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while ((!HostA.ReadGlobalBool("__done") || !HostB.ReadGlobalBool("__done")) &&
                   std::chrono::steady_clock::now() < Deadline)
            {
                if (HostA.HasError())
                {
                    Error = "host A error: " + HostA.LastError();
                    return false;
                }
                if (HostB.HasError())
                {
                    Error = "host B error: " + HostB.LastError();
                    return false;
                }
                HostA.Pump();
                HostB.Pump();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            if (!Require(HostA.ReadGlobalBool("__done") && HostB.ReadGlobalBool("__done"), Error,
                         "alternating Pump did not complete both hosts"))
                return false;
        }
        if (!Require(HostB.ExecuteModule(
                         "import { TsFixture } from 'ModuleB'; globalThis.__afterA = String(await TsFixture.ComputeAsync(5));",
                         "b-after-a.mjs"),
                     Error, "host B after host A destruction: " + HostB.LastError()))
            return false;
        std::string AfterA;
        if (!Require(WaitForGlobalString(HostB, "__afterA", AfterA), Error,
                     "host B did not survive host A destruction"))
            return false;
        if (!Require(AfterA == "10", Error, "host B result after independent destruction"))
            return false;

        AgentEngine::Interop::Registry SourceA;
        AgentEngine::Interop::Registry SourceB;
        if (auto Status = RegisterAgentTsFixtureTS(SourceA); !Require(static_cast<bool>(Status), Error,
                Status ? "register concurrent source A" : Status.error()))
            return false;
        if (auto Status = RegisterAgentTsFixtureTS(SourceB); !Require(static_cast<bool>(Status), Error,
                Status ? "register concurrent source B" : Status.error()))
            return false;
        std::atomic<bool> PassedA{false};
        std::atomic<bool> PassedB{false};
        auto RunThread = [](const char* ModuleName, AgentEngine::Interop::Registry Source,
                            std::atomic<bool>& Passed)
        {
            AgentEngine::Interop::QuickJS::Host ThreadHost;
            if (!ThreadHost.MountModule(ModuleName, std::move(Source)))
                return;
            const std::string SourceText =
                std::string("import { TsFixture } from '") + ModuleName +
                "'; globalThis.__threadResult = String(await TsFixture.ComputeAsync(11));";
            if (!ThreadHost.ExecuteModule(SourceText, "thread.mjs"))
                return;
            std::string Value;
            if (!WaitForGlobalString(ThreadHost, "__threadResult", Value))
                return;
            Passed.store(Value == "22");
        };
        std::thread ThreadA(RunThread, "ThreadA", std::move(SourceA), std::ref(PassedA));
        std::thread ThreadB(RunThread, "ThreadB", std::move(SourceB), std::ref(PassedB));
        ThreadA.join();
        ThreadB.join();
        if (!Require(PassedA.load() && PassedB.load(), Error,
                     "concurrent Host instances did not complete independently"))
            return false;
        return true;
    }

    bool RunAsyncStressTests(std::string& Error)
    {
        using namespace AgentEngine;
        using namespace AgentEngine::Interop::QuickJS;
        Host StressHost;
        if (!Require(MountFixture(StressHost, "AgentTsFixture"), Error,
                     "mount stress fixture: " + StressHost.LastError()))
            return false;
        if (!Require(StressHost.ExecuteModule(
                         "import { TsFixture } from 'AgentTsFixture'; "
                         "const values = []; "
                         "for (let i = 0; i < 200; i += 1) values.push(TsFixture.ComputeAsync(i)); "
                         "const doubled = await Promise.all(values); "
                         "globalThis.__stress = String(doubled.reduce((a, b) => a + b, 0));",
                         "stress.mjs"),
                     Error, "execute async stress: " + StressHost.LastError()))
            return false;
        std::string Stress;
        if (!Require(WaitForGlobalString(StressHost, "__stress", Stress), Error,
                     "async stress timeout: " + StressHost.LastError()))
            return false;
        if (!Require(Stress == "39800", Error, "async stress result"))
            return false;

        auto Pool = std::make_shared<FThreadPool>(2);
        {
            HostOptions Options;
            Options.ThreadPool = Pool;
            Options.WorkerThreads = 2;
            Options.MemoryLimitBytes = 64 * 1024 * 1024;
            Options.MaxStackSizeBytes = 1024 * 1024;
            Host SharedPoolHost(Options);
            if (!Require(MountFixture(SharedPoolHost, "AgentTsFixture"), Error,
                         "mount shared-pool fixture: " + SharedPoolHost.LastError()))
                return false;
            if (!Require(SharedPoolHost.ExecuteModule(
                             "import { TsFixture } from 'AgentTsFixture'; "
                             "TsFixture.WaitAsync(100).then(() => { globalThis.__late = true; });",
                             "shared-pool.mjs"),
                         Error, "queue shared-pool async work: " + SharedPoolHost.LastError()))
                return false;
        }
        std::atomic<int> PoolResult{0};
        if (!Require(Pool->Submit([&] { PoolResult.store(1); }), Error,
                     "shared pool remains usable after Host destruction"))
            return false;
        Pool->Drain();
        if (!Require(PoolResult.load() == 1, Error, "shared pool task did not run"))
            return false;
        return true;
    }

    bool RunErrorStackTests(std::string& Error)
    {
        using namespace AgentEngine::Interop::QuickJS;
        Host Host;
        if (!Require(!Host.ExecuteModule(
                         "function stackBoom() { throw new Error('stack boom'); } stackBoom();",
                         "stack.mjs"),
                     Error, "throwing module should fail"))
            return false;
        const std::string Message = Host.LastError();
        if (!Require(Message.find("stack boom") != std::string::npos, Error,
                     "LastError preserves the exception message"))
            return false;
        if (!Require(Message.find("stack.mjs") != std::string::npos, Error,
                     "LastError preserves the JS stack location: " + Message))
            return false;
        return true;
    }

    bool RunErrorValueTests(std::string& Error)
    {
        using namespace AgentEngine::Interop::QuickJS;
        Host Host;
        if (!Require(!Host.ExecuteModule("throw Object.create(null);", "throw-null.mjs"), Error,
                     "throwing a null-prototype object should fail"))
            return false;
        if (!Require(Host.HasError(), Error, "unprintable throw records an error"))
            return false;
        if (!Require(Host.LastError().find("QuickJS") != std::string::npos, Error,
                     "unprintable throw uses a QuickJS fallback message: " + Host.LastError()))
            return false;
        if (!Require(!Host.ExecuteModule("throw Symbol();", "throw-symbol.mjs"), Error,
                     "throwing a Symbol should fail"))
            return false;
        if (!Require(!Host.ExecuteModule(
                         "throw { toString() { throw new Error('nested toString'); } };",
                         "throw-nested.mjs"),
                     Error, "throwing an object with a throwing toString should fail"))
            return false;
        if (!Require(Host.ExecuteModule("globalThis.__afterThrow = 1;", "after-throw.mjs"), Error,
                     "environment remains usable after unprintable throws: " + Host.LastError()))
            return false;
        if (!Require(Host.ReadGlobalBool("__afterThrow"), Error,
                     "script executes after unprintable throws"))
            return false;
        return true;
    }

    bool RunTimerEdgeTests(std::string& Error)
    {
        using namespace AgentEngine::Interop::QuickJS;
        Host Host;
        if (!Require(Host.ExecuteModule(
                         "globalThis.__longTimer = setTimeout(() => {}, 4294967296);",
                         "long-timer.mjs"),
                     Error, "schedule oversized timer: " + Host.LastError()))
            return false;
        const auto Delay = Host.NextTimerDelay();
        if (!Require(Delay.has_value() && Delay->count() > 1000, Error,
                     "oversized timer delay is clamped instead of wrapping to zero"))
            return false;
        if (!Require(Host.ExecuteModule("clearTimeout(globalThis.__longTimer);", "clear-long.mjs"),
                     Error, "clear oversized timer"))
            return false;
        if (!Require(!Host.NextTimerDelay().has_value(), Error,
                     "cleared oversized timer leaves no delay"))
            return false;
        return true;
    }

    bool RunLoggerTests(std::string& Error)
    {
        using namespace AgentEngine;
        using namespace AgentEngine::Interop::QuickJS;
        auto Logger = std::make_shared<FLogger>();
        Logger->ClearSinks();
        Logger->SetMinimumLevel(ELogLevel::Debug);
        int LoggerCalls = 0;
        Logger->AddSink([&](const FLogRecord&) { ++LoggerCalls; });
        int HostSinkCalls = 0;
        HostOptions Options;
        Options.Logger = Logger;
        Options.LogSink = [&](const FLogRecord&) { ++HostSinkCalls; };
        Host Host(Options);
        Logger->Log(ELogLevel::Info, "external", "direct");
        if (!Require(LoggerCalls == 1 && HostSinkCalls == 0, Error,
                     "Host must not mutate an externally shared logger"))
            return false;
        if (!Require(Host.ExecuteModule("console.log('through-host');", "logger.mjs"), Error,
                     "execute console log: " + Host.LastError()))
            return false;
        if (!Require(LoggerCalls == 2 && HostSinkCalls == 1, Error,
                     "Host console reaches the shared logger and configured sink once"))
            return false;
        return true;
    }
}

int main()
{
    using namespace AgentEngine::Interop;

    try
    {
        Registry Source;
        if (auto Status = RegisterAgentTsFixtureTS(Source); !Status)
            return Fail(Status.error());

        QuickJS::Host Host;
        if (!Host.MountModule("AgentTsFixture", std::move(Source)))
            return Fail(Host.LastError());

        const std::string Suite = ReadFile(AGENT_SHARED_ACCEPTANCE_PATH);
        if (!Host.ExecuteModule(Suite, "shared-acceptance.mjs"))
            return Fail(Host.LastError());

        const char* Driver = R"JS(
import * as AgentTsFixture from 'AgentTsFixture';
(async () => {
    try {
        const results = await globalThis.__agentAcceptanceRun(AgentTsFixture.TsFixture, AgentTsFixture);
        if (results.length === 0)
            throw new Error('shared acceptance suite returned no results');
        globalThis.__agentAcceptancePassed = results.every(result => result.ok);
        globalThis.__agentAcceptanceJson = JSON.stringify(results);
    } catch (error) {
        globalThis.__agentAcceptancePassed = false;
        globalThis.__agentAcceptanceJson = JSON.stringify({ error: String(error && error.stack || error) });
    }
    globalThis.__agentAcceptanceDone = true;
})();
)JS";
        if (!Host.ExecuteModule(Driver, "acceptance-driver.mjs"))
            return Fail(Host.LastError());

        const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (!Host.ReadGlobalBool("__agentAcceptanceDone"))
        {
            if (Host.HasError())
                return Fail(Host.LastError());
            if (std::chrono::steady_clock::now() >= Deadline)
                return Fail("timed out waiting for the shared acceptance suite at '" +
                            Host.ReadGlobalString("__agentAcceptanceProgress") + "'; partial: " +
                            Host.ReadGlobalString("__agentAcceptancePartial"));
            Host.Pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        const bool bPassed = Host.ReadGlobalBool("__agentAcceptancePassed");
        const std::string Json = Host.ReadGlobalString("__agentAcceptanceJson");
        if (!bPassed)
            return Fail(Json.empty() ? Host.LastError() : Json);

        // 验证顶层 throw 与被拒绝的顶层 await 都返回失败并设置 LastError。
        if (Host.ExecuteModule("throw new Error('top-level boom');", "throw.mjs") ||
            !Host.HasError() || Host.LastError().find("top-level boom") == std::string::npos)
            return Fail("QuickJS top-level throw was not reported as an error: " + Host.LastError());
        if (Host.ExecuteModule("await Promise.reject(new Error('await boom'));", "await.mjs") ||
            !Host.HasError() || Host.LastError().find("await boom") == std::string::npos)
            return Fail("QuickJS rejected top-level await was not reported as an error: " + Host.LastError());

        // 验证等待原生异步工作后才抛错的延迟模块异常同样能被 Pump() 捕获。
        const char* DelayedThrow = R"JS(
import { TsFixture } from 'AgentTsFixture';
await TsFixture.WaitAsync(20);
throw new Error('delayed module boom');
)JS";
        if (!Host.ExecuteModule(DelayedThrow, "delayed-throw.mjs"))
            return Fail("Delayed module should initially remain pending: " + Host.LastError());
        const auto DelayedDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!Host.HasError() && std::chrono::steady_clock::now() < DelayedDeadline)
        {
            Host.Pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (!Host.HasError() || Host.LastError().find("delayed module boom") == std::string::npos)
            return Fail("QuickJS delayed module rejection was not reported: " + Host.LastError());

        // 验证 ScriptDispatcher::Post 支持只可移动任务（捕获 std::unique_ptr）。
        struct MoveOnlyDispatcher final : ScriptDispatcher
        {
            std::vector<ScriptTask> Queue;
            bool IsScriptThread() const override { return true; }
            bool Post(ScriptTask Task) override
            {
                Queue.push_back(std::move(Task));
                return true;
            }
            std::expected<std::any, Error> InvokeSync(ScriptSyncTask Task) override
            {
                return Task();
            }
        };
        MoveOnlyDispatcher Dispatcher;
        int MovedValue = 0;
        auto Payload = std::make_unique<int>(42);
        if (!Dispatcher.Post([&MovedValue, Data = std::move(Payload)]() mutable { MovedValue = *Data; }))
            return Fail("Move-only task Post returned false");
        for (auto& Task : Dispatcher.Queue)
            Task();
        if (MovedValue != 42)
            return Fail("Move-only task did not preserve captured unique_ptr value");

        std::string Error;
        if (!RunLoaderTests(Error) || !RunStaticGetterMountTests(Error) || !RunConsoleTests(Error) ||
            !RunTimerTests(Error) ||
            !RunResetTests(Error) || !RunMultiHostTests(Error) || !RunAsyncStressTests(Error) ||
            !RunErrorStackTests(Error) || !RunErrorValueTests(Error) ||
            !RunTimerEdgeTests(Error) || !RunLoggerTests(Error))
            return Fail(Error);

        std::cout << "QuickJS shared acceptance passed: " << Json << '\n';
        return 0;
    }
    catch (const std::exception& Exception)
    {
        return Fail(Exception.what());
    }
}
