#pragma once

#include <AgentEngine/Reflection/Annotations.h>

namespace Demo
{
    /**
     * Add a delta to the in-process counter.
     * The value lives in the serving process.
     * @param Delta Signed amount added to the current value.
     */
    AGENT_FUNCTION(CLIImport, CLICategory = "counter", CLIName = "increment")
    int IncrementCounter(int Delta);

    /**
     * Read the in-process counter.
     * @param Scale Multiplier applied to the stored value.
     */
    AGENT_FUNCTION(CLIImport, CLICategory = "counter", CLIName = "get",
                   CLIDefault(Scale = "1"))
    int GetCounter(int Scale);
}
