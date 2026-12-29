#include "Types.h"
#include <AgentEngine/Reflection/Types.h>

AgentEngine::RegistrationResult RegisterAgentTypeTestsTypes(AgentEngine::TypeRegistry& Registry);

int main()
{
    AgentEngine::TypeRegistry Registry;
    if (!RegisterAgentTypeTestsTypes(Registry))
        return 5;
    // 同一批类型重复注册必须返回错误，并保留首次注册的数据。
    if (RegisterAgentTypeTestsTypes(Registry))
        return 6;
    const auto* Kind = Registry.Find("Test::AssetKind");
    const auto* Asset = Registry.Find("Test::Asset");
    const auto* Task = Registry.Find("Test::ImportTask");
    if (!Kind || Kind->Kind != AgentEngine::TypeKind::Enum)
        return 1;
    auto Mesh = Kind->EnumValues.find("Mesh");
    if (Mesh == Kind->EnumValues.end() || Mesh->second != "2")
        return 1;
    if (!Asset || Asset->Kind != AgentEngine::TypeKind::Struct || Asset->Properties.size() != 2 ||
        Asset->Properties[0].Name != "Name" || Asset->Properties[1].Name != "Kind")
        return 2;
    if (!Task || Task->Base != "Test::Task" || !Registry.Find(Task->Base) ||
        Task->Methods.size() != 1 || Task->Methods[0].Name != "Run" || Registry.Find("Missing"))
        return 3;

    // 验证通过运行时名称读写真实资源的字符串和枚举属性。
    Test::Asset Resource{"Brick", Test::AssetKind::Texture};
    if (!Registry.SetProperty(Resource, "Name", std::string("Wall")) || Resource.Name != "Wall")
        return 7;
    if (!Registry.SetProperty(Resource, "Kind", Test::AssetKind::Mesh))
        return 8;
    const auto Value = Registry.GetProperty(Resource, "Kind");
    const auto* Enum = Value ? std::any_cast<Test::AssetKind>(&*Value) : nullptr;
    if (!Enum || *Enum != Test::AssetKind::Mesh)
        return 9;

    // 从基类引用触发虚调用，派生实现中的 Super::Run 必须只进入一次原生基类实现。
    Test::ImportTask Derived;
    const Test::Task& Base = Derived;
    return Base.Run() == "base/import" ? 0 : 4;
}
