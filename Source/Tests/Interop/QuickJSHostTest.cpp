#include <AgentEngine/Interop/QuickJS/Host.h>
#include <AgentEngine/Interop/Registry.h>

#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>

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

        std::cout << "QuickJS shared acceptance passed: " << Json << '\n';
        return 0;
    }
    catch (const std::exception& Exception)
    {
        return Fail(Exception.what());
    }
}
