#pragma once

#include <AgentEngine/CLI/Registry.h>
#include <AgentEngine/Reflection/Annotations.h>
#include <string>
#include "AgentCLICommands/Commands/Members.generated.h"

namespace Demo
{
    AGENT_CLASS()
    class MemberTool
    {
        AGENT_GENERATED_BODY()
    public:
        /** Describe the host-provided receiver. */
        AGENT_FUNCTION(CLIImport, CLICategory = "member", CLIName = "describe",
                       CLIReceiver = "command", CLIDefault(Prefix = "hello"))
        std::string Describe(const std::string& Prefix) const;

        /** Add two integers without a receiver. */
        AGENT_FUNCTION(CLIImport, CLICategory = "member", CLIName = "add")
        static int Add(int Left, int Right);

    private:
        AGENT_FUNCTION(CLIImport, CLICategory = "member", CLIName = "secret")
        int Secret(int Value) const;
    };

    struct MemberStore
    {
        MemberTool Tool;
    };
}

template<>
struct AgentEngine::ObjectResolver<Demo::MemberTool>
{
    static constexpr auto Format = "member-id";
    static Demo::MemberTool* Resolve(const AgentEngine::CommandContext& Context, std::string_view Id);
};
