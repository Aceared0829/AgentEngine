#pragma once

#include <AgentEngine/Reflection/Annotations.h>
#include <expected>
#include <memory>
#include <string>
#define HOST_API
#include "AgentHostTests/Reflection/HostIntegration.generated.h"

namespace Host
{
    // 外部参数类型相同，两个 CLI 键分别绑定按值和按常量引用传递的自由函数。
    AGENT_FUNCTION(CLIImport, CLICategory = "test", CLIName = "value")
    inline std::string Select(std::string Input) { return "value:" + Input; }

    AGENT_FUNCTION(CLIImport, CLICategory = "test", CLIName = "reference")
    inline std::string Select(const std::string& Input) { return "reference:" + Input; }

    using Text = std::string;
    AGENT_FUNCTION(CLIImport, CLICategory="check", CLIName="validate")
    // 扫描时允许标记与声明之间出现注释、属性和导出宏。
    [[nodiscard]] HOST_API inline std::expected<Text, Text> Validate(Text const& Input)
    {
        if (Input.empty())
            return std::unexpected("Empty input");
        return Input;
    }

    AGENT_STRUCT()
    struct Outer
    {
        AGENT_GENERATED_BODY()
        AGENT_STRUCT()
        struct Inner
        {
            AGENT_GENERATED_BODY()
            AGENT_PROPERTY()
            int Count = 0;
        };
    };

    AGENT_CLASS()
    class Base
    {
        AGENT_GENERATED_BODY()
    public:
        virtual ~Base() = default;
        AGENT_PROPERTY()
        int X = 0;
    };

    AGENT_STRUCT()
    struct Mid : Base
    {
        AGENT_GENERATED_BODY()
    };

    AGENT_STRUCT()
    struct Other
    {
        AGENT_GENERATED_BODY()
        virtual ~Other() = default;
        AGENT_PROPERTY()
        int X = 2;
    };

    AGENT_STRUCT()
    struct Derived : Mid, Other
    {
        AGENT_GENERATED_BODY()
        AGENT_ENUM()
        enum class Mode { On, Off };
        AGENT_PROPERTY()
        inline static int Total = 1;
        AGENT_PROPERTY(ReadOnly)
        inline static int Limit = 9;
        /** Visible through a polymorphic base. */
        AGENT_PROPERTY()
        int Value = 5;
        AGENT_PROPERTY()
        std::unique_ptr<int> Data;
        int Short(int) { return -1; }
        AGENT_FUNCTION()
        int Short(int Value, int Extra = 7) { return Value + Extra; }

        AGENT_FUNCTION()
        int Inspect() const & noexcept { return Value; }
        AGENT_FUNCTION()
        int Read(const std::unique_ptr<int>& Input) const { return *Input; }
    };
}
