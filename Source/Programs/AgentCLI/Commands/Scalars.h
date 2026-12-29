#pragma once

#include <AgentEngine/Reflection/Annotations.h>
#include <expected>
#include <string>

namespace Demo
{
    enum class Mode { Fast = 1, Slow = 2 };

    /** Add two integers. */
    AGENT_FUNCTION(CLIImport, CLICategory = "test", CLIName = "add")
    int Add(int Left, int Right);

    /** Negate a boolean value. */
    AGENT_FUNCTION(CLIImport, CLICategory = "test", CLIName = "negate")
    bool Negate(bool Value);

    /** Multiply two floating-point values. */
    AGENT_FUNCTION(CLIImport, CLICategory = "test", CLIName = "scale")
    double Scale(double Value, double Factor);

    /** Return the selected mode. */
    AGENT_FUNCTION(CLIImport, CLICategory = "test", CLIName = "mode")
    Mode ModeByName(Mode Value);

    /** Reject negative input as a business failure. */
    AGENT_FUNCTION(CLIImport, CLICategory = "test", CLIName = "positive")
    std::expected<int, std::string> Positive(int Value);

    /** Return an enum through the expected error channel. */
    AGENT_FUNCTION(CLIImport, CLICategory = "test", CLIName = "expected-mode")
    std::expected<Mode, std::string> ExpectedMode(Mode Value);

    /** Repeat text using CLI defaults. */
    AGENT_FUNCTION(CLIImport, CLICategory = "test", CLIName = "repeat",
                   CLIDefault(Text = "a,b", Count = "3"))
    std::string Repeat(const std::string& Text, int Count);

    /** Select a mode when the option is omitted. */
    AGENT_FUNCTION(CLIImport, CLICategory = "test", CLIName = "default-mode",
                   CLIDefault(Value = "Slow"))
    Mode DefaultMode(Mode Value);
}
