#pragma once

#include <cstdint>
#include <expected>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace AgentEngine
{
    /**
     * 零依赖 RFC 8259 JSON DOM。对象使用有序 map，序列化结果逐字节确定。
     * 整数与浮点数保留为不同变体；整数优先使用 int64_t，超过其范围时保留为 uint64_t。
     */
    class FJsonValue
    {
    public:
        using Array = std::vector<FJsonValue>;
        using Object = std::map<std::string, FJsonValue, std::less<>>;

        enum class EType
        {
            Null,
            Boolean,
            Integer,
            Number,
            String,
            Array,
            Object,
        };

        FJsonValue() noexcept = default;
        FJsonValue(std::nullptr_t) noexcept {}
        FJsonValue(bool Value) noexcept : Data(Value) {}
        FJsonValue(int Value) noexcept : Data(static_cast<std::int64_t>(Value)) {}
        FJsonValue(std::int64_t Value) noexcept : Data(Value) {}
        FJsonValue(double Value) noexcept : Data(Value) {}
        FJsonValue(std::string Value) : Data(std::move(Value)) {}
        FJsonValue(const char* Value) : Data(Value ? std::string(Value) : std::string()) {}
        FJsonValue(Array Value) : Data(std::move(Value)) {}
        FJsonValue(Object Value) : Data(std::move(Value)) {}

        [[nodiscard]] EType Type() const noexcept;
        [[nodiscard]] bool IsNull() const noexcept { return Type() == EType::Null; }
        [[nodiscard]] bool IsBoolean() const noexcept { return Type() == EType::Boolean; }
        [[nodiscard]] bool IsInteger() const noexcept { return Type() == EType::Integer; }
        /** 当前整数超出 int64_t 范围并以 uint64_t 保存。 */
        [[nodiscard]] bool IsUnsignedInteger() const noexcept;
        [[nodiscard]] bool IsNumber() const noexcept
        {
            return Type() == EType::Integer || Type() == EType::Number;
        }
        [[nodiscard]] bool IsString() const noexcept { return Type() == EType::String; }
        [[nodiscard]] bool IsArray() const noexcept { return Type() == EType::Array; }
        [[nodiscard]] bool IsObject() const noexcept { return Type() == EType::Object; }

        [[nodiscard]] bool AsBoolean() const;
        [[nodiscard]] std::int64_t AsInteger() const;
        [[nodiscard]] std::uint64_t AsUnsignedInteger() const;
        [[nodiscard]] double AsNumber() const;
        [[nodiscard]] const std::string& AsString() const;
        [[nodiscard]] std::string& AsString();
        [[nodiscard]] const Array& AsArray() const;
        [[nodiscard]] Array& AsArray();
        [[nodiscard]] const Object& AsObject() const;
        [[nodiscard]] Object& AsObject();

        /** 紧凑（默认）或带两空格缩进的美化序列化；非有限浮点数抛出异常。 */
        [[nodiscard]] std::string Serialize(bool bPretty = false) const;

        /** 解析完整 JSON 文本；失败时返回带字节偏移的错误说明。 */
        [[nodiscard]] static std::expected<FJsonValue, std::string> Parse(std::string_view Text);
        /** 构造无损整数；不超过 int64_t 上限时仍使用有符号存储。 */
        [[nodiscard]] static FJsonValue FromUnsignedInteger(std::uint64_t Value);

    private:
        using Storage =
            std::variant<std::nullptr_t, bool, std::int64_t, double, std::uint64_t, std::string, Array, Object>;
        Storage Data{};
    };
}
