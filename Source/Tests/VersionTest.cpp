#include <AgentEngine/Version.h>

#include <string>

static_assert(AgentEngine::VersionInfo{0, 9, 9} < AgentEngine::VersionInfo{0, 10, 0});
static_assert(AgentEngine::VersionInfo{1, 0, 1} > AgentEngine::VersionInfo{1, 0, 0});

int main()
{
    if (AgentEngine::GetVersion() != EXPECTED_VERSION)
    {
        return 1;
    }

    const auto [Major, Minor, Patch] = AgentEngine::GetVersionInfo();
    const auto NumericVersion =
        std::to_string(Major) + "." + std::to_string(Minor) + "." + std::to_string(Patch);
    return NumericVersion == EXPECTED_VERSION ? 0 : 1;
}
