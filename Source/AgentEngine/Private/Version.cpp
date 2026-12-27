#include <AgentEngine/Version.h>

namespace AgentEngine
{
    std::string_view GetVersion() noexcept
    {
        return AGENT_ENGINE_VERSION;
    }
}
