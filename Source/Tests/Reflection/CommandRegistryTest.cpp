#include <AgentEngine/CLI/Registry.h>

#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#define CHECK(Condition) do { if (!(Condition)) { std::cerr << #Condition << '\n'; return 1; } } while (false)

namespace
{
    AgentEngine::Command MakeCommand(std::string Name, std::string Origin)
    {
        return {"test", std::move(Name), "test command", "test function", std::move(Origin), {}, true,
            [](const AgentEngine::CommandContext&, std::span<const std::string>) -> AgentEngine::InvocationResult
            {
                return std::string{};
            }};
    }

    bool List(AgentEngine::CommandRegistry& Registry, std::string& Output)
    {
        std::ostringstream Out, Err;
        if (Registry.Run(std::vector<std::string_view>{"commands", "list", "--json"}, {}, Out, Err) != 0)
            return false;
        Output = Out.str();
        return true;
    }
}

int main()
{
    AgentEngine::CommandRegistry Registry;
    CHECK(Registry.Add(MakeCommand("existing", "first.cpp:1")));

    // 与已有键冲突时，批内先出现的合法命令也不能残留。
    std::vector<AgentEngine::Command> Conflicting{MakeCommand("fresh", "second.cpp:1"),
                                                  MakeCommand("existing", "second.cpp:2")};
    auto Conflict = Registry.Add(Conflicting);
    CHECK(!Conflict && Conflict.error().find("first.cpp:1") != std::string::npos &&
          Conflict.error().find("second.cpp:2") != std::string::npos);
    std::string Output;
    CHECK(List(Registry, Output));
    CHECK(Output.find("existing") != std::string::npos && Output.find("fresh") == std::string::npos);

    // 批内重复同样不能发布任何条目。
    std::vector<AgentEngine::Command> Repeated{MakeCommand("one", "third.cpp:1"),
                                               MakeCommand("one", "third.cpp:2")};
    CHECK(!Registry.Add(Repeated));
    CHECK(List(Registry, Output));
    CHECK(Output.find("one") == std::string::npos);

    // 合法批次一次发布，空批次保持注册表不变。
    std::vector<AgentEngine::Command> Valid{MakeCommand("one", "fourth.cpp:1"),
                                            MakeCommand("two", "fourth.cpp:2")};
    CHECK(Registry.Add(Valid));
    CHECK(Registry.Add(std::vector<AgentEngine::Command>{}));
    CHECK(List(Registry, Output));
    CHECK(Output.find("existing") != std::string::npos && Output.find("one") != std::string::npos &&
          Output.find("two") != std::string::npos);

    // 单条入口继续遵守原有冲突语义。
    CHECK(!Registry.Add(MakeCommand("one", "fifth.cpp:1")));

    // 旧式带选项名的 CommandError 继续映射为对象解析失败。
    auto Legacy = MakeCommand("legacy", "sixth.cpp:1");
    Legacy.Invoke = [](const AgentEngine::CommandContext&, std::span<const std::string>) -> AgentEngine::InvocationResult
    {
        return std::unexpected(AgentEngine::CommandError{"--asset", "Unknown object"});
    };
    CHECK(Registry.Add(std::move(Legacy)));
    std::ostringstream Out, Err;
    CHECK(Registry.Run(std::vector<std::string_view>{"test", "legacy", "--json"}, {}, Out, Err) == 4);
    CHECK(Out.str().find("OBJECT_NOT_FOUND") != std::string::npos &&
          Out.str().find("--asset") != std::string::npos);

    auto WideNumber = MakeCommand("wide-number", "seventh.cpp:1");
    WideNumber.ReturnsVoid = false;
    WideNumber.ResultType = AgentEngine::ValueType::Number;
    WideNumber.Invoke = [](const AgentEngine::CommandContext&, std::span<const std::string>) -> AgentEngine::InvocationResult
    {
        return std::string("1e309");
    };
    CHECK(Registry.Add(std::move(WideNumber)));
    Out.str("");
    Err.str("");
    CHECK(Registry.Run(std::vector<std::string_view>{"test", "wide-number", "--json"}, {}, Out, Err) == 4);
    CHECK(Out.str().find("\"ok\":false") != std::string::npos &&
          Out.str().find("INVALID_VALUE") != std::string::npos);
    auto WideInvoked = Registry.InvokeJson("test", "wide-number", {}, {});
    CHECK(!WideInvoked && WideInvoked.error().Kind == AgentEngine::CommandErrorKind::InvalidValue);

    auto BadInteger = MakeCommand("bad-integer", "eighth.cpp:1");
    BadInteger.ReturnsVoid = false;
    BadInteger.ResultType = AgentEngine::ValueType::Integer;
    BadInteger.Invoke = [](const AgentEngine::CommandContext&, std::span<const std::string>) -> AgentEngine::InvocationResult
    {
        return std::string("not-an-int");
    };
    CHECK(Registry.Add(std::move(BadInteger)));
    Out.str("");
    Err.str("");
    CHECK(Registry.Run(std::vector<std::string_view>{"test", "bad-integer", "--json"}, {}, Out, Err) == 4);
    CHECK(Out.str().find("\"ok\":false") != std::string::npos &&
          Out.str().find("INVALID_VALUE") != std::string::npos);
    auto IntegerInvoked = Registry.InvokeJson("test", "bad-integer", {}, {});
    CHECK(!IntegerInvoked && IntegerInvoked.error().Kind == AgentEngine::CommandErrorKind::InvalidValue);
    return 0;
}
