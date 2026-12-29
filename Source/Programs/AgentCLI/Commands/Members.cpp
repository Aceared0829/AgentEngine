#include "Members.h"

std::string Demo::MemberTool::Describe(const std::string& Prefix) const
{
    return Prefix + ":member";
}

int Demo::MemberTool::Add(int Left, int Right)
{
    return Left + Right;
}

int Demo::MemberTool::Secret(int Value) const
{
    return Value * 2;
}

Demo::MemberTool* AgentEngine::ObjectResolver<Demo::MemberTool>::Resolve(
    const AgentEngine::CommandContext& Context, std::string_view Id)
{
    auto* Store = Context.Find<Demo::MemberStore>();
    return Store && Id == "main" ? &Store->Tool : nullptr;
}
