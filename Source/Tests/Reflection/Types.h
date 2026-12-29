#pragma once

#include <AgentEngine/Reflection/Annotations.h>
#include <string>
#include "AgentTypeTests/Reflection/Types.generated.h"

namespace Test
{
    /** 使用显式数值验证枚举元数据与原生声明一致。 */
    AGENT_ENUM()
    enum class AssetKind { Texture = 1, Mesh = 2 };

    /** 验证字符串和枚举属性的反射读写。 */
    AGENT_STRUCT()
    struct Asset
    {
        AGENT_GENERATED_BODY()
        /** 资源显示名称。 */
        AGENT_PROPERTY()
        std::string Name;
        /** 资源所属类别。 */
        AGENT_PROPERTY()
        AssetKind Kind;
    };

    /** 用于验证虚调用的原生基类。 */
    AGENT_CLASS()
    class Task
    {
        AGENT_GENERATED_BODY()
    public:
        virtual ~Task() = default;
        virtual std::string Run() const { return "base"; }
    };

    /** 通过生成的 Super 别名复用基类行为。 */
    AGENT_CLASS()
    class ImportTask : public Task
    {
        AGENT_GENERATED_BODY()
    public:
        AGENT_FUNCTION()
        std::string Run() const override { return Super::Run() + "/import"; }
    };
}
