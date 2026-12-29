#include "Lifetime.h"
#include <AgentEngine/Reflection/Types.h>
#include <array>
#include <iostream>

AgentEngine::RegistrationResult RegisterAgentLifetimeTestsTypes(AgentEngine::TypeRegistry& Registry);

#define CHECK(Condition) do { if (!(Condition)) { std::cerr << #Condition << '\n'; return 1; } } while (false)

template<class T>
bool Matches(const AgentEngine::ReflectionResult& Result, const T& Expected)
{
    const auto* Value = Result ? std::any_cast<T>(&*Result) : nullptr;
    return Value && *Value == Expected;
}

int main()
{
    using enum AgentEngine::ReflectionError;
    using Test::Resource;
    static_assert(!std::is_copy_constructible_v<AgentEngine::DynamicObject>);
    static_assert(std::is_nothrow_move_constructible_v<AgentEngine::DynamicObject>);

    AgentEngine::TypeRegistry Registry;
    CHECK(RegisterAgentLifetimeTestsTypes(Registry));
    const auto& Types = Registry;
    const auto* Info = Types.Find("Test::Resource");
    CHECK(Info && Info->Constructors.size() == 2);
    CHECK(Info->Constructors[0].RequiredArguments == 0);
    CHECK(Info->Constructors[1].RequiredArguments == 1);

    // 校验失败不运行任何构造函数。没有标记的隐式构造函数不对外公开。
    CHECK(!Types.Find("Test::Plain"));
    CHECK(Types.Create("Test::Plain") == std::unexpected(UnknownType));
    std::array<std::any, 1> Text{std::string("internal")};
    CHECK(Types.Create("Test::Choice", Text) == std::unexpected(TypeMismatch));
    CHECK(Types.Create("Unknown") == std::unexpected(UnknownType));
    CHECK(Types.Create("Test::Entity") == std::unexpected(NotConstructible));
    CHECK(Types.Create("Test::Abstract") == std::unexpected(NotConstructible));
    std::array<std::any, 1> Invalid{2.5};
    CHECK(Types.Create("Test::Resource", Invalid) == std::unexpected(TypeMismatch));
    std::array<std::any, 3> Excess{1, 2, 3};
    CHECK(Types.Create("Test::Resource", Excess) == std::unexpected(ArgumentCount));
    std::array<std::any, 1> Short{short{4}};
    CHECK(Types.Create("Test::Choice", Short) == std::unexpected(AmbiguousOverload));
    CHECK(Types.Create("Test::Choice", Short, Types.Find("Test::Choice")->Constructors[0].Signature));
    CHECK(Resource::Created == 0);

    {
        auto First = Types.Create("Test::Resource");
        CHECK(First && First->Get<Resource>() && !First->Get<Test::Entity>());
        CHECK(Types.GetProperty(*First, "LocalOnly") == std::unexpected(UnknownMember));
        CHECK(Types.Invoke(*First, "ClearLocal") == std::unexpected(UnknownMember));
        CHECK(Matches(Types.GetProperty(*First, "Value"), 7));
        CHECK(Types.SetProperty(*First, "Value", 9));
        CHECK(Matches(Types.Invoke(*First, "Read"), 18));
        CHECK(Types.SetProperty(std::as_const(*First), "Value", 2) == std::unexpected(ReadOnly));
        std::array<std::any, 2> Args{std::string("Brick"), short{5}};
        auto Second = Types.Create("Test::Resource", Args);
        CHECK(Second && Matches(Types.GetProperty(*Second, "Name"), std::string("Brick")));
        CHECK(Matches(Types.Invoke(*Second, "Read"), 10));

        // 移动赋值释放原实例，移出后的句柄可安全查询和重复重置。
        auto* Address = Second->Get<Resource>();
        *First = std::move(*Second);
        CHECK(First->Get<Resource>() == Address && !*Second);
        CHECK(Types.Invoke(*Second, "Read") == std::unexpected(InvalidObject));
        CHECK(Resource::Destroyed == 1);
        First->Reset();
        First->Reset();
        CHECK(Types.GetProperty(*First, "Value") == std::unexpected(InvalidObject));
        CHECK(Types.SetProperty(*First, "Value", 1) == std::unexpected(InvalidObject));
        CHECK(Resource::Destroyed == 2);
    }
    {
        auto Third = Types.Create("Test::Resource", Short);
        CHECK(Third && Third->Get<Resource>()->Value == 4);
        auto Owner = std::move(*Third);
        CHECK(Owner && !*Third);
    }
    CHECK(Resource::Created == 3 && Resource::Destroyed == 3);

    // 删除器随对象移动，创建它的注册表可以先销毁。
    auto Detached = []() -> AgentEngine::CreationResult
    {
        AgentEngine::TypeRegistry Temporary;
        if (!RegisterAgentLifetimeTestsTypes(Temporary))
            return std::unexpected(UnknownType);
        return Temporary.Create("Test::Resource");
    }();
    CHECK(Detached && Resource::Created == 4);
    Detached->Reset();
    CHECK(Resource::Destroyed == 4);
}
