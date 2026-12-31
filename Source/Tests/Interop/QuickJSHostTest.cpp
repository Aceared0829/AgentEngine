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
        std::cout << "QuickJS shared acceptance passed: " << Json << '\n';
        return 0;
    }
    catch (const std::exception& Exception)
    {
        return Fail(Exception.what());
    }
}
