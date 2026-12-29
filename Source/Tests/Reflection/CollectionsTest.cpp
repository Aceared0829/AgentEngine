#include "Collections.h"
#include <AgentEngine/Reflection/Types.h>
#include <iostream>

AgentEngine::RegistrationResult RegisterAgentCollectionTestsTypes(AgentEngine::TypeRegistry& Registry);

#define CHECK(Condition) do { if (!(Condition)) { std::cerr << #Condition << '\n'; return 1; } } while (false)

template<class T>
bool Matches(const AgentEngine::ReflectionResult& Result, const T& Expected)
{
    const auto* Value = Result ? std::any_cast<T>(&*Result) : nullptr;
    return Value && *Value == Expected;
}

int main()
{
    using enum AgentEngine::ContainerOperation;
    using enum AgentEngine::ReflectionError;
    using Test::State;
    AgentEngine::TypeRegistry Registry;
    CHECK(RegisterAgentCollectionTestsTypes(Registry));
    const auto& Types = Registry;
    Test::Inventory Object;
    const auto* Info = Types.Find("Test::Inventory");
    CHECK(Info && Info->Properties.front().Container);
    CHECK(Info->Properties.front().Container->ElementType == typeid(int));
    CHECK(Info->Properties.front().Container->Kind == AgentEngine::ContainerKind::Sequence);

    CHECK(Types.EnumFromString<State>("Missing") == State::Missing);
    CHECK(Types.EnumFromString<State>("Alias") == State::Ready);
    CHECK(Types.EnumToString(State::Alias) == "Ready");
    CHECK(Types.EnumFromString<Test::Wide>("Max") == Test::Wide::Max);
    CHECK(Types.EnumToString(Test::Wide::Max) == "Max");
    CHECK(Types.EnumFromString<State>("missing") == std::unexpected(UnknownEnumName));
    CHECK(Types.EnumToString(static_cast<State>(8)) == std::unexpected(UnknownEnumValue));
    CHECK(Types.EnumFromString("Test::Inventory", "Ready") == std::unexpected(TypeMismatch));
    const auto Ready = Types.EnumFromString("Test::State", "Ready");
    CHECK(Ready && Types.SetProperty(Object, "Status", *Ready) && Object.Status == State::Ready);

    // 序列原位修改，失败时保留原值。索引和元素复用无损转换。
    CHECK(Types.AccessContainer(Object, "Numbers", Add, short{3}));
    CHECK(Types.AccessContainer(Object, "Numbers", Set, 0, 4.0));
    CHECK(Types.AccessContainer(Object, "Numbers", Set, 0, 4.5) == std::unexpected(TypeMismatch));
    CHECK(Types.AccessContainer(Object, "Numbers", Erase, 1));
    CHECK(Object.Numbers == std::vector<int>({4, 3}));
    CHECK(Types.AccessContainer(Object, "Numbers", Get, 2) == std::unexpected(OutOfRange));
    CHECK(Matches(Types.AccessContainer(Object, "Flags", Get, 0), true));
    CHECK(Types.AccessContainer(Object, "Flags", Set, 0, false) && !Object.Flags[0]);
    CHECK(Types.AccessContainer(Object, "Slots", Set, 1, 8) && Object.Slots[1] == 8);
    CHECK(Types.AccessContainer(Object, "Slots", Clear) == std::unexpected(FixedSize));
    CHECK(Types.AccessContainer(Object, "Queue", Add, std::string("next")));
    CHECK(Object.Queue.front() == "next");
    CHECK(Types.AccessContainer(Object, "History", Add, 5));
    CHECK(Matches(Types.AccessContainer(Object, "History", Get, 0), 5));
    CHECK(Types.AccessContainer(Object, "History", Clear) && Object.History.empty());

    // 映射查询不能隐式插入，Add 拒绝覆盖，Set 明确允许更新。
    const std::string Key = "brick";
    CHECK(Types.AccessContainer(Object, "States", Get, Key) == std::unexpected(KeyNotFound));
    CHECK(Object.States.empty());
    CHECK(Types.AccessContainer(Object, "States", Add, Key, *Ready));
    CHECK(Types.AccessContainer(Object, "States", Add, Key, State::Missing) == std::unexpected(DuplicateKey));
    CHECK(Matches(Types.AccessContainer(Object, "States", Get, Key), State::Ready));
    CHECK(Types.AccessContainer(Object, "States", Set, Key, State::Missing));
    CHECK(Object.States.begin()->second == State::Missing);
    CHECK(Types.AccessContainer(Object, "Names", Set, 7, Key));
    auto KeysResult = Types.AccessContainer(Object, "Names", Keys);
    auto* KeysList = KeysResult ? std::any_cast<std::vector<std::any>>(&*KeysResult) : nullptr;
    CHECK(KeysList && KeysList->size() == 1 && Matches(KeysList->front(), 7));
    CHECK(Types.AccessContainer(Object, "Names", Erase, 7) && Object.Names.empty());
    CHECK(Types.AccessContainer(Object, "Ids", Add, 1) && Object.Ids.contains(1));
    CHECK(Types.AccessContainer(Object, "Tags", Add, Key));
    CHECK(Matches(Types.AccessContainer(std::as_const(Object), "Tags", Get, Key), Key));
    CHECK(Types.AccessContainer(std::as_const(Object), "Tags", Erase, Key) == std::unexpected(ReadOnly));
    CHECK(Types.AccessContainer(Object, "Fixed", Clear) == std::unexpected(ReadOnly));
    CHECK(Types.AccessContainer(Object, "Hidden", Size) == std::unexpected(UnknownMember));
    CHECK(Types.AccessContainer(Object, "Status", Size) == std::unexpected(NotContainer));

    auto Owner = Types.Create("Test::Inventory");
    CHECK(Owner && Matches(Types.AccessContainer(*Owner, "Numbers", Size), std::size_t{2}));
    Owner->Reset();
    CHECK(Types.AccessContainer(*Owner, "Numbers", Size) == std::unexpected(InvalidObject));
}
