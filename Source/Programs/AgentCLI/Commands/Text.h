#pragma once

#include <AgentEngine/Reflection/Annotations.h>
#include <string>

namespace Text
{
    /**
     * Join two strings.
     * Preserves whitespace in both inputs.
     * @param Left First part.
     *             This line stays in the source.
     * @param Right Second part.
     */
    AGENT_FUNCTION(CLIImport, CLICategory = "text", CLIName = "join")
    std::string Join(const std::string& Left, const std::string& Right);
}
