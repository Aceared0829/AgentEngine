#pragma once

#include <AgentEngine/CLI/Registry.h>
#include <AgentEngine/Reflection/Annotations.h>
#include <string>

namespace Demo
{
    /** 资源由宿主解析和持有。命令只需通过 ID 取得对象。 */
    struct Asset
    {
        std::string Name;
    };

    struct AssetStore
    {
        Asset Brick;
    };

    /**
     * Return the name of an asset by ID.
     * @param Asset 宿主解析得到的借用对象，调用期间有效。
     */
    AGENT_FUNCTION(CLIImport, CLICategory = "asset", CLIName = "name")
    std::string GetAssetName(Asset* Asset);
}

/** 示例宿主的资源目录只包含 textures/brick，未知 ID 返回空指针。 */
template<>
struct AgentEngine::ObjectResolver<Demo::Asset>
{
    static constexpr auto Format = "asset-id";
    static Demo::Asset* Resolve(const AgentEngine::CommandContext& Context, std::string_view Id);
};
