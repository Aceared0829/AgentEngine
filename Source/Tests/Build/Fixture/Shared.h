#pragma once

#include <AgentEngine/Reflection/Annotations.h>
#include "Detail.h"
#include "Owner/Shared.generated.h"

namespace Fixture
{
#if FIXTURE_CONFIG == 1
    AGENT_STRUCT()
    struct DebugOnly
    {
        AGENT_GENERATED_BODY()
        AGENT_PROPERTY()
        int Value = 1;
    };
#else
    AGENT_STRUCT()
    struct ReleaseOnly
    {
        AGENT_GENERATED_BODY()
        AGENT_PROPERTY()
        int Value = 2;
    };
#endif

#if FIXTURE_VALUE == 1
    AGENT_STRUCT()
    struct Enabled
    {
        AGENT_GENERATED_BODY()
        AGENT_PROPERTY()
        int Value = 3;
    };
#endif
}
