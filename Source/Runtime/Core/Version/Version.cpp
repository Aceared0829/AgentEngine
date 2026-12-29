#include <AgentEngine/Version.h>

namespace AgentEngine
{
    std::string_view GetVersion() noexcept
    {
        return AGENT_ENGINE_VERSION;
    }

    VersionInfo GetVersionInfo() noexcept
    {
        return {
            AGENT_ENGINE_VERSION_MAJOR,
            AGENT_ENGINE_VERSION_MINOR,
            AGENT_ENGINE_VERSION_PATCH,
        };
    }
}

