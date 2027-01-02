#pragma once

#include <AgentEngine/Core/Memory/ByteBuffer.h>
#include <AgentEngine/Reflection/Annotations.h>

#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "AgentStructuredCliTests/Reflection/StructuredCli.generated.h"

namespace StructuredCli
{
    AGENT_ENUM()
    enum class Channel { Left, Right };

    inline bool operator<(Channel Left, Channel Right)
    {
        return static_cast<int>(Left) < static_cast<int>(Right);
    }

    AGENT_STRUCT()
    struct Retry
    {
        AGENT_GENERATED_BODY()
        /** 重试次数。 */
        AGENT_PROPERTY()
        int Count = 0;
        AGENT_PROPERTY()
        std::string Name;
        bool operator==(const Retry&) const = default;
    };

    /**
     * 保存配置。
     * 第二行。
     * @param Config 配置对象。
     *     续行。
     * @param Note 备注。
     */
    AGENT_FUNCTION(CLIImport, CLICategory = "struct", CLIName = "save",
                   CLIDefault(Config = "{\"Count\":4,\"Name\":\"a\"}", Note = "hi"))
    inline std::string Save(const Retry& Config, const std::string& Note)
    {
        return Config.Name + ":" + std::to_string(Config.Count) + ":" + Note;
    }

    /** 对整数序列求和。 */
    AGENT_FUNCTION(CLIImport, CLICategory = "struct", CLIName = "sum")
    inline int Sum(const std::vector<int>& Values)
    {
        int Total = 0;
        for (int Value : Values)
            Total += Value;
        return Total;
    }

    /** 原样返回可选配置。 */
    AGENT_FUNCTION(CLIImport, CLICategory = "struct", CLIName = "pick")
    inline std::optional<Retry> Pick(const std::optional<Retry>& Value)
    {
        return Value;
    }

    /** 回显字节缓冲。 */
    AGENT_FUNCTION(CLIImport, CLICategory = "struct", CLIName = "bytes")
    inline AgentEngine::FByteBuffer EchoBytes(const AgentEngine::FByteBuffer& Bytes)
    {
        return Bytes;
    }

    /** 按 JSON 类别区分整数和字符串。 */
    AGENT_FUNCTION(CLIImport, CLICategory = "struct", CLIName = "tag")
    inline std::variant<int, std::string> Tag(const std::variant<int, std::string>& Value)
    {
        return Value;
    }

    /** 按已反射枚举键汇总。 */
    AGENT_FUNCTION(CLIImport, CLICategory = "struct", CLIName = "channels")
    inline int ByChannel(const std::map<Channel, int>& Values)
    {
        int Total = 0;
        for (const auto& [Key, Value] : Values)
        {
            (void)Key;
            Total += Value;
        }
        return Total;
    }

    /** 返回无损的无符号 64 位整数。 */
    AGENT_FUNCTION(CLIImport, CLICategory = "struct", CLIName = "wide")
    inline std::uint64_t Wide()
    {
        return std::numeric_limits<std::uint64_t>::max();
    }

    /** 回显 long double，用于验证结构化 JSON 的范围声明。 */
    AGENT_FUNCTION(CLIImport, CLICategory = "struct", CLIName = "long-double")
    inline long double EchoLongDouble(long double Value)
    {
        return Value;
    }

    /** 返回超出 double 范围的 long double，用于验证 JSON 数值输出错误处理。 */
    AGENT_FUNCTION(CLIImport, CLICategory = "struct", CLIName = "wide-long-double")
    inline long double WideLongDouble()
    {
        return static_cast<long double>(std::numeric_limits<double>::max()) * 10.0L;
    }
}
