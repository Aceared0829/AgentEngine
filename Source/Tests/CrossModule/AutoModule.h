#pragma once

#include "CoreModule.h"

#include <AgentEngine/Reflection/Annotations.h>

#include "AgentAppAutoModule/AutoModule.generated.h"

namespace AgentAuto
{
    AGENT_FUNCTION(TSExport)
    AgentCore::CoreMode EchoMode(AgentCore::CoreMode Mode);
}
