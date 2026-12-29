#include "HostIntegration.h"
#include "Commands/Assets.h"
#include <array>
#include <iostream>
#include <sstream>

AgentEngine::RegistrationResult RegisterAgentHostTestsTypes(AgentEngine::TypeRegistry&);
AgentEngine::RegistrationResult RegisterAgentHostTestsCLI(AgentEngine::CommandRegistry&);
AgentEngine::RegistrationResult RegisterAgentCLICommandsCLI(AgentEngine::CommandRegistry&);

#define CHECK(Condition) do { if (!(Condition)) { std::cerr << #Condition << '\n'; return 1; } } while (false)

int main(int ArgCount, char** ArgsList)
{
    using enum AgentEngine::ReflectionError;
    AgentEngine::TypeRegistry Types;
    CHECK(RegisterAgentHostTestsTypes(Types));
    Host::Outer::Inner Inner;
    CHECK(Types.SetProperty(Inner, "Count", 21) && Inner.Count == 21);
    Host::Derived Object;
    Host::Other& Base = Object;
    auto Borrowed = Types.GetProperty(Base, "Data");
    CHECK(Borrowed && std::any_cast<std::reference_wrapper<const std::unique_ptr<int>>>(&*Borrowed));
    const auto* Reflected = Types.Find("Host::Derived");
    CHECK(Reflected && Reflected->Properties[0].bStatic && Reflected->Properties[1].bReadOnly);
    CHECK(Reflected->Properties[2].Description == "Visible through a polymorphic base.");
    CHECK(Reflected->Methods[0].ReturnType == typeid(int));
    CHECK(Types.SetProperty(Base, "Value", 8) && Object.Value == 8);
    CHECK(Types.SetProperty(std::as_const(Base), "Value", 9) == std::unexpected(ReadOnly));
    CHECK(Types.GetProperty(Base, "X") == std::unexpected(AmbiguousMember));
    CHECK(Types.SetStaticProperty("Host::Derived", "Total", 4));
    CHECK(Types.SetProperty(std::as_const(Base), "Total", 7));
    CHECK(Types.SetStaticProperty("Host::Derived", "Limit", 0) == std::unexpected(ReadOnly));
    auto Total = Types.GetStaticProperty("Host::Derived", "Total");
    CHECK(Total && *std::any_cast<int>(&*Total) == 7);
    CHECK(Types.EnumToString(Host::Derived::Mode::On) == "On");
    std::array<std::any, 1> ShortArgs{3};
    auto Short = Types.Invoke(Base, "Short", ShortArgs);
    CHECK(Short && *std::any_cast<int>(&*Short) == 10);
    auto Inspect = Types.Invoke(std::as_const(Base), "Inspect");
    CHECK(Inspect && *std::any_cast<int>(&*Inspect) == 8);
    auto Data = std::make_unique<int>(17);
    std::array<std::any, 1> Input{std::cref(Data)};
    auto Read = Types.Invoke(Base, "Read", Input);
    CHECK(Read && *std::any_cast<int>(&*Read) == 17);

    AgentEngine::CommandRegistry Commands;
    CHECK(RegisterAgentHostTestsCLI(Commands));
    CHECK(RegisterAgentCLICommandsCLI(Commands));
    if (ArgCount > 1)
    {
        std::vector<std::string_view> Arguments(ArgsList + 1, ArgsList + ArgCount);
        return Commands.Run(Arguments);
    }
    Demo::AssetStore First{{"first"}}, Second{{"second"}};
    AgentEngine::CommandContext A, B;
    A.Bind(First);
    B.Bind(Second);
    std::ostringstream Out, Err;
    auto Run = [&](const auto& Context, std::initializer_list<std::string_view> Args)
    {
        Out.str({});
        Err.str({});
        return Commands.Run(Args, Context, Out, Err);
    };
    CHECK(Run(A, {"asset", "name", "--asset", "textures/brick"}) == 0 && Out.str() == "first\n");
    CHECK(Run(B, {"asset", "name", "--asset", "textures/brick"}) == 0 && Out.str() == "second\n");
    CHECK(Run(A, {"text", "join", "--left", "--foo", "--right", "--json"}) == 0 && Out.str() == "--foo--json\n");
    CHECK(Run(A, {"--json", "commands", "list"}) == 0 && Out.str().contains("schemaVersion"));
    CHECK(Run(A, {"check", "validate", "--input", "", "--json"}) == 5 && Out.str().contains("COMMAND_FAILED"));
}
