#include <AgentEngine/Interop/QuickJS/Host.h>
#include <AgentEngine/Interop/Registry.h>

#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>

AgentEngine::RegistrationResult RegisterAgentCoreModuleTS(AgentEngine::Interop::Registry&);
AgentEngine::RegistrationResult RegisterAgentAppModuleTS(AgentEngine::Interop::Registry&);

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
        std::cerr << "Cross-module QuickJS acceptance failed: " << Message << '\n';
        return 1;
    }

    bool WaitFor(AgentEngine::Interop::QuickJS::Host& Host, const char* Done,
                 const char* Passed, const char* Json, std::string& Error)
    {
        const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (!Host.ReadGlobalBool(Done))
        {
            if (Host.HasError())
            {
                Error = Host.LastError();
                return false;
            }
            if (std::chrono::steady_clock::now() >= Deadline)
            {
                Error = std::string("timed out at '") +
                        Host.ReadGlobalString("__agentCrossProgress") + "'; partial: " +
                        Host.ReadGlobalString("__agentCrossPartial");
                return false;
            }
            Host.Pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (!Host.ReadGlobalBool(Passed))
        {
            Error = Host.ReadGlobalString(Json);
            if (Error.empty())
                Error = Host.LastError();
            return false;
        }
        return true;
    }

    const char* SuitePath = AGENT_CROSS_ACCEPTANCE_PATH;

    const char* IndependentDriver = R"JS(
import * as CoreModule from 'AgentCoreModule';
import * as AppModule from 'AgentAppModule';
(async () => {
    try {
        const results = await globalThis.__agentCrossRun(CoreModule.AgentCore, AppModule.AgentApp);
        globalThis.__crossPassed = results.length > 0 && results.every(result => result.ok);
        globalThis.__crossJson = JSON.stringify(results);
    } catch (error) {
        globalThis.__crossPassed = false;
        globalThis.__crossJson = JSON.stringify({ error: String(error && error.stack || error) });
    }
    globalThis.__crossDone = true;
})();
)JS";

    const char* CombinedDriver = R"JS(
import * as Combined from 'Combined';
(async () => {
    try {
        const results = await globalThis.__agentCrossRun(Combined.AgentCore, Combined.AgentApp);
        globalThis.__crossPassed = results.length > 0 && results.every(result => result.ok);
        globalThis.__crossJson = JSON.stringify(results);
    } catch (error) {
        globalThis.__crossPassed = false;
        globalThis.__crossJson = JSON.stringify({ error: String(error && error.stack || error) });
    }
    globalThis.__crossDone = true;
})();
)JS";
}

int main()
{
    using namespace AgentEngine::Interop;
    try
    {
        const std::string Suite = ReadFile(SuitePath);

        {
            Registry Core;
            if (auto Status = RegisterAgentCoreModuleTS(Core); !Status)
                return Fail(Status.error());
            Registry App;
            if (auto Status = RegisterAgentAppModuleTS(App); !Status)
                return Fail(Status.error());
            QuickJS::Host Host;
            if (!Host.MountModule("AgentCoreModule", std::move(Core)) ||
                !Host.MountModule("AgentAppModule", std::move(App)))
                return Fail(Host.LastError());
            if (!Host.ExecuteModule(Suite, "cross-acceptance.mjs") ||
                !Host.ExecuteModule(IndependentDriver, "cross-driver.mjs"))
                return Fail(Host.LastError());
            std::string Error;
            if (!WaitFor(Host, "__crossDone", "__crossPassed", "__crossJson", Error))
                return Fail("independent mount: " + Error);
        }

        {
            Registry Combined;
            if (auto Status = RegisterAgentCoreModuleTS(Combined); !Status)
                return Fail(Status.error());
            if (auto Status = RegisterAgentAppModuleTS(Combined); !Status)
                return Fail(Status.error());
            QuickJS::Host Host;
            if (!Host.MountModule("Combined", std::move(Combined)))
                return Fail(Host.LastError());
            if (!Host.ExecuteModule(Suite, "cross-acceptance.mjs") ||
                !Host.ExecuteModule(CombinedDriver, "cross-driver.mjs"))
                return Fail(Host.LastError());
            std::string Error;
            if (!WaitFor(Host, "__crossDone", "__crossPassed", "__crossJson", Error))
                return Fail("unified registry: " + Error);
        }

        std::cout << "Cross-module QuickJS acceptance passed\n";
        return 0;
    }
    catch (const std::exception& Exception)
    {
        return Fail(Exception.what());
    }
}
