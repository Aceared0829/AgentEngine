#pragma once

#include <AgentEngine/Reflection/Annotations.h>
#include <expected>
#include <string>
#include "ScalarTypes.h"

namespace Demo
{

    /** Add two integers. */
    AGENT_FUNCTION(CLIImport, CLICategory = "test", CLIName = "add")
    int Add(int Left, int Right);

    /** Negate a boolean value. */
    AGENT_FUNCTION(CLIImport, CLICategory = "test", CLIName = "negate")
    bool Negate(bool Value);

    /** Multiply two floating-point values. */
    AGENT_FUNCTION(CLIImport, CLICategory = "test", CLIName = "scale")
    double Scale(double Value, double Factor);

    /** Check a wide long double default. */
    AGENT_FUNCTION(CLIImport, CLICategory = "test", CLIName = "long-default",
                   CLIDefault(Value = "1e309"))
    bool LongDefault(long double Value);

    /** Return the selected mode. */
    AGENT_FUNCTION(CLIImport, CLICategory = "test", CLIName = "mode")
    Mode ModeByName(Mode Value);

    /** Reject negative input as a business failure. */
    AGENT_FUNCTION(CLIImport, CLICategory = "test", CLIName = "positive")
    std::expected<int, std::string> Positive(int Value);

    /** Return an enum through the expected error channel. */
    AGENT_FUNCTION(CLIImport, CLICategory = "test", CLIName = "expected-mode")
    std::expected<Mode, std::string> ExpectedMode(Mode Value);

    /** Return the selected mode through a const reference. */
    AGENT_FUNCTION(CLIImport, CLICategory = "test", CLIName = "mode-ref")
    Mode ModeRef(const Mode& Value);

    /** Add integers through const references. */
    AGENT_FUNCTION(CLIImport, CLICategory = "test", CLIName = "add-ref")
    int AddRef(const int& Left, const int& Right);

    /** Repeat text using CLI defaults. */
    AGENT_FUNCTION(CLIImport, CLICategory = "test", CLIName = "repeat",
                   CLIDefault(Text = "a,b", Count = "3"))
    std::string Repeat(const std::string& Text, int Count);

    /** Select a mode when the option is omitted. */
    AGENT_FUNCTION(CLIImport, CLICategory = "test", CLIName = "default-mode",
                   CLIDefault(Value = "Slow"))
    Mode DefaultMode(Mode Value);
}
