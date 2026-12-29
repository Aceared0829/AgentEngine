#include "Dynamic.h"
#include "Multiple.h"
#include <limits>
#include <AgentEngine/Reflection/Types.h>
#include <array>
#include <iostream>


AgentEngine::RegistrationResult RegisterAgentDynamicTestsTypes(AgentEngine::TypeRegistry& Registry);

// 使用显式检查，确保 Release 构建也执行每一次反射调用。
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
    AgentEngine::TypeRegistry Registry;
    CHECK(RegisterAgentDynamicTestsTypes(Registry));
    const auto& Types = Registry;
    Test::DoubleCounter Counter;
    const auto& ConstCounter = Counter;

    CHECK(Types.SetProperty(Counter, "Count", 3));
    CHECK(Counter.Count == 3);
    CHECK(Matches(Types.GetProperty(ConstCounter, "Count"), 3));
    CHECK(Types.SetProperty(Counter, "Label", std::string("bad")) == std::unexpected(ReadOnly));
    CHECK(Types.SetProperty(Counter, "Id", 0) == std::unexpected(ReadOnly));
    CHECK(Types.SetProperty(ConstCounter, "Count", 99) == std::unexpected(ReadOnly));
    CHECK(Types.SetProperty(Counter, "Count", 3.5) == std::unexpected(TypeMismatch));
    CHECK(Types.GetProperty(Counter, "Internal") == std::unexpected(UnknownMember));
    CHECK(Types.GetProperty(Counter.Internal, "Count") == std::unexpected(UnknownType));
    CHECK(Counter.Count == 3 && Counter.Label == "counter" && Counter.Id == 42);

    // 继承的元数据绑定 Counter::Add，原生虚分派仍应进入 DoubleCounter::Add。
    std::array<std::any, 1> Amount{4};
    CHECK(Types.Invoke(ConstCounter, "Add", Amount) == std::unexpected(ReadOnly));
    CHECK(Types.Invoke(Counter, "Add") == std::unexpected(ArgumentCount));
    CHECK(Types.Invoke(Counter, "Missing") == std::unexpected(UnknownMember));
    CHECK(Matches(Types.Invoke(Counter, "Add", Amount), 11));
    CHECK(Counter.Count == 11);

    std::array<std::any, 2> Args{std::string("count-"), false};
    CHECK(Types.Invoke(Counter, "Rename", Args) == std::unexpected(TypeMismatch));
    CHECK(Counter.Label == "counter");
    Args[1] = 5;
    auto Renamed = Types.Invoke(Counter, "Rename", Args);
    CHECK(Renamed && !Renamed->has_value());
    CHECK(Matches(Types.Invoke(ConstCounter, "Describe"), std::string("count-5")));

    // 友元访问限于已标记成员。私有、受保护和只读规则可以同时生效。
    Test::Vault Vault;
    const auto& ReadOnlyVault = Vault;
    CHECK(Types.SetProperty(Vault, "Value", 8));
    CHECK(Matches(Types.GetProperty(ReadOnlyVault, "Value"), 8));
    CHECK(Types.SetProperty(Vault, "Calls", 9) == std::unexpected(ReadOnly));
    CHECK(Types.SetProperty(ReadOnlyVault, "Value", 0) == std::unexpected(ReadOnly));
    CHECK(Types.GetProperty(Vault, "Hidden") == std::unexpected(UnknownMember));
    CHECK(Matches(Types.Invoke(ReadOnlyVault, "ProtectedValue"), 8));

    // 相同名称按参数个数和精确类型选取。未标记的 double 重载不可见。
    CHECK(Matches(Types.Invoke(Vault, "Update", Amount), 12));
    std::array<std::any, 1> Text{std::string("asset")};
    CHECK(Matches(Types.Invoke(Vault, "Update", Text), 5));
    std::array<std::any, 2> Pair{1, 2};
    CHECK(Matches(Types.Invoke(Vault, "Update", Pair), 3));
    std::array<std::any, 1> Floating{3.5};
    CHECK(Types.Invoke(Vault, "Update", Floating) == std::unexpected(TypeMismatch));
    CHECK(Types.Invoke(Vault, "Update") == std::unexpected(ArgumentCount));
    CHECK(Types.Invoke(ReadOnlyVault, "Update", Amount) == std::unexpected(ReadOnly));
    CHECK(Matches(Types.Invoke(Vault, "Inspect"), -3));
    CHECK(Matches(Types.Invoke(ReadOnlyVault, "Inspect"), 3));
    CHECK(Matches(Types.InvokeExact(Vault, "Inspect", "int () const"), 3));

    // 值与常量引用被 std::any 擦除后同形。歧义时不能通过实际调用来试探。
    CHECK(Types.Invoke(Vault, "Choose", Amount) == std::unexpected(AmbiguousOverload));
    CHECK(Matches(Types.GetProperty(Vault, "Calls"), 3));
    CHECK(Matches(Types.InvokeExact(Vault, "Choose", "int (int)", Amount), 4));
    CHECK(Matches(Types.InvokeExact(Vault, "Choose", "int (const int &)", Amount), 105));

    // 静态调用按类型名查找，不需要实例，且不会误选同名实例方法。
    CHECK(Matches(Types.InvokeStatic("Test::Vault", "Scale"), 12));
    CHECK(Matches(Types.InvokeStatic("Test::Vault", "Scale", Amount), 12));
    CHECK(Matches(Types.InvokeStatic("Test::Vault", "Scale", Pair), 2));
    CHECK(Matches(Types.InvokeStatic("Test::Vault", "Scale", Text), std::string("assetasset")));
    CHECK(Types.InvokeStatic("Missing", "Scale") == std::unexpected(UnknownType));
    CHECK(Types.InvokeStatic("Test::Vault", "Inspect") == std::unexpected(UnknownMember));
    CHECK(Types.Invoke(Vault, "Scale") == std::unexpected(UnknownMember));
    CHECK(Matches(Types.Invoke(Vault, "Adjust"), 4));

    int Output = 10;
    std::array<std::any, 1> Ref{std::ref(Output)};
    CHECK(Matches(Types.InvokeStatic("Test::Vault", "Increment", Ref), 12));
    CHECK(Output == 12);
    CHECK(Types.InvokeStatic("Test::Vault", "Increment", Amount) == std::unexpected(TypeMismatch));
    std::array<std::any, 2> Wrong{std::ref(Output), false};
    CHECK(Types.InvokeStatic("Test::Vault", "Increment", Wrong) == std::unexpected(TypeMismatch));
    CHECK(Output == 12);
    CHECK(Types.Invoke(ReadOnlyVault, "Export", Ref));
    CHECK(Output == 9);
    CHECK(Types.Invoke(Vault, "Combine", Amount) == std::unexpected(AmbiguousOverload));
    CHECK(Matches(Types.InvokeExact(Vault, "Combine", "int (int, int) const", Amount), 5));
    CHECK(Matches(Types.InvokeExact(Vault, "Combine", "int (int, bool) const", Amount), 8));
    CHECK(Matches(Types.Invoke(Vault, "Combine", Pair), 3));
    CHECK(Types.Invoke(Vault, "Combine", Args) == std::unexpected(TypeMismatch));

    // 第二基类的地址需要调整，同名字段和方法不可按声明顺序静默选取。
    Test::Both Both;
    const auto* Info = Types.Find("Test::Both");
    CHECK(Info && Info->Bases.size() == 2 && Info->Bases[1].Name == "Test::Right");
    CHECK(Both.First() == 1);
    CHECK(Types.GetProperty(Both, "Common") == std::unexpected(AmbiguousMember));
    CHECK(Types.SetProperty(Both, "Common", 0) == std::unexpected(AmbiguousMember));
    CHECK(Types.Invoke(Both, "Read") == std::unexpected(AmbiguousOverload));
    CHECK(Matches(Types.Invoke(static_cast<Test::Right&>(Both), "Read"), 2));
    CHECK(Types.SetProperty(Both, "Level", 7.0));
    CHECK(Matches(Types.GetProperty(std::as_const(Both), "Level"), 7u));
    CHECK(Types.SetProperty(std::as_const(Both), "Level", 0) == std::unexpected(ReadOnly));
    CHECK(Types.SetProperty(Both, "Level", -1) == std::unexpected(TypeMismatch));
    CHECK(Types.SetProperty(Both, "Level", 1.25) == std::unexpected(TypeMismatch));
    CHECK(Types.SetProperty(Both, "Level", true) == std::unexpected(TypeMismatch));
    CHECK(Matches(Types.Invoke(Both, "Increase", Amount), 11u));
    CHECK(Both.Level == 11 && Both.Left::Common == 1 && Both.Right::Common == 2);

    // 跨类型转换须无损，尤其不能把 2^64 误当作 uint64_t 的有效上界。
    CHECK(Types.SetProperty(Both, "Large", 0x1p63));
    CHECK(Types.SetProperty(Both, "Large", 0x1p64) == std::unexpected(TypeMismatch));
    CHECK(Both.Large == (std::uint64_t{1} << 63));
    CHECK(Types.SetProperty(Both, "Ratio", 0.5));
    CHECK(Types.SetProperty(Both, "Ratio", 16777217) == std::unexpected(TypeMismatch));
    CHECK(Types.SetProperty(Both, "Ratio", std::numeric_limits<double>::infinity()) == std::unexpected(TypeMismatch));
    CHECK(Types.SetProperty(Both, "Ratio", std::numeric_limits<double>::quiet_NaN()) == std::unexpected(TypeMismatch));
    CHECK(Both.Ratio == 0.5f);
    std::array<std::any, 1> Whole{3.0};
    CHECK(Matches(Types.InvokeStatic("Test::Both", "Pick", Whole), 2));
    CHECK(Matches(Types.InvokeStatic("Test::Both", "Pick", Amount), 1));
    CHECK(Matches(Types.InvokeStatic("Test::Vault", "Scale", Whole), 9));
    std::array<std::any, 1> Short{short{3}};
    CHECK(Types.InvokeStatic("Test::Both", "Pick", Short) == std::unexpected(AmbiguousOverload));
    short Small = 3;
    std::array<std::any, 1> ShortRef{std::ref(Small)};
    CHECK(Types.InvokeStatic("Test::Vault", "Increment", ShortRef) == std::unexpected(TypeMismatch));

    // 非虚菱形包含两个独立 Left，虚菱形共享同一 Left。
    Test::Diamond Separate;
    CHECK(Types.GetProperty(Separate, "Common") == std::unexpected(AmbiguousMember));
    CHECK(Types.Invoke(Separate, "Read") == std::unexpected(AmbiguousOverload));
    Test::SharedDiamond Shared;
    CHECK(Types.SetProperty(Shared, "Common", short{6}));
    CHECK(Matches(Types.Invoke(std::as_const(Shared), "Read"), 6));
}
