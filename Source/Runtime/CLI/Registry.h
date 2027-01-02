#pragma once

#include <AgentEngine/Reflection/Json.h>
#include <AgentEngine/Reflection/Types.h>
#include <array>
#include <charconv>
#include <cmath>
#include <istream>
#include <limits>
#include <ostream>
#include <typeindex>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace AgentEngine
{
    /** 宿主为每个会话提供服务。借用的服务由宿主持有，必须覆盖调用期间。 */
    class CommandContext
    {
    public:
        template<class T>
        void Bind(T& Service) { Services.insert_or_assign(typeid(T), std::addressof(Service)); }

        template<class T>
        T* Find() const
        {
            auto It = Services.find(typeid(T));
            return It == Services.end() ? nullptr : static_cast<T*>(It->second);
        }

    private:
        std::map<std::type_index, void*> Services;
    };

    /** 宿主按对象类型特化解析器，提供 Format 和 Resolve(Context, Id)。 */
    template<class T>
    struct ObjectResolver;

    /** 命令的机器可读值类型。枚举对外仍使用字符串名称。 */
    enum class ValueType { String, Boolean, Integer, Number, Enum, Object, Structured };

    enum class CommandErrorKind { Business, InvalidValue, ObjectNotFound, MissingParameter, UnknownOption };

    /** 参数解析错误带有选项名，业务错误提供可显示的失败原因。 */
    struct CommandError
    {
        std::string Flag;
        std::string Message;
        CommandErrorKind Kind = CommandErrorKind::Business;
    };

    using InvocationResult = std::expected<std::string, CommandError>;

    template<class T>
    InvocationResult AdaptResult(std::expected<T, std::string> Result)
    {
        if (!Result)
            return std::unexpected(CommandError{{}, std::move(Result.error())});
        if constexpr (std::is_void_v<T>)
            return std::string{};
        else
            return std::move(*Result);
    }

    template<class T, class Formatter>
    InvocationResult AdaptResult(std::expected<T, std::string> Result, Formatter Format)
    {
        if (!Result)
            return std::unexpected(CommandError{{}, std::move(Result.error())});
        if constexpr (std::is_void_v<T>)
            return std::string{};
        else
            return Format(*Result);
    }

    namespace Detail
    {
        inline CommandError InvalidValue(std::string_view Flag, std::string_view Message)
        {
            return {std::string(Flag), std::string(Message), CommandErrorKind::InvalidValue};
        }

        template<std::integral T>
        std::expected<T, CommandError> ParseInteger(std::string_view Text, std::string_view Flag)
        {
            using Wide = std::conditional_t<std::is_signed_v<T>, long long, unsigned long long>;
            Wide Value{};
            const auto* Begin = Text.data();
            const auto* End = Begin + Text.size();
            const auto [Ptr, Error] = std::from_chars(Begin, End, Value, 10);
            if (Error != std::errc{} || Ptr != End)
                return std::unexpected(InvalidValue(Flag, "Invalid integer value"));
            if (!std::in_range<T>(Value))
                return std::unexpected(InvalidValue(Flag, "Integer value out of range"));
            return static_cast<T>(Value);
        }

        template<std::floating_point T>
        std::expected<T, CommandError> ParseNumber(std::string_view Text, std::string_view Flag)
        {
            T Value{};
            const auto* Begin = Text.data();
            const auto* End = Begin + Text.size();
            const auto [Ptr, Error] = std::from_chars(Begin, End, Value, std::chars_format::general);
            if (Error != std::errc{} || Ptr != End || !std::isfinite(Value))
                return std::unexpected(InvalidValue(Flag, "Invalid number value"));
            return Value;
        }

        inline std::expected<bool, CommandError> ParseBoolean(std::string_view Text, std::string_view Flag)
        {
            if (Text == "true")
                return true;
            if (Text == "false")
                return false;
            return std::unexpected(InvalidValue(Flag, "Invalid boolean value"));
        }

        template<class T, std::size_t N>
        std::expected<T, CommandError> ParseEnum(std::string_view Text, std::string_view Flag,
                                                 const std::array<std::pair<std::string_view, T>, N>& Values)
        {
            for (const auto& [Name, Value] : Values)
                if (Name == Text)
                    return Value;
            return std::unexpected(InvalidValue(Flag, "Invalid enum value"));
        }

        template<std::integral T>
        std::string FormatInteger(T Value)
        {
            std::array<char, 64> Buffer{};
            const auto [End, Error] = std::to_chars(Buffer.data(), Buffer.data() + Buffer.size(), Value);
            return Error == std::errc{} ? std::string(Buffer.data(), End) : "null";
        }

        template<std::floating_point T>
        std::string FormatNumber(T Value)
        {
            if (!std::isfinite(Value))
                return "null";
            std::array<char, 128> Buffer{};
            const auto [End, Error] = std::to_chars(Buffer.data(), Buffer.data() + Buffer.size(), Value,
                                                    std::chars_format::general, std::numeric_limits<T>::max_digits10);
            return Error == std::errc{} ? std::string(Buffer.data(), End) : "null";
        }

        /** 文本命令适配器读取当前注册表。InvokeJson 直接接收指针，不依赖这里。 */
        inline const TypeRegistry*& CliTypeRegistry()
        {
            static thread_local const TypeRegistry* Active = nullptr;
            return Active;
        }

        struct CliTypeRegistryScope
        {
            const TypeRegistry* Previous;
            explicit CliTypeRegistryScope(const TypeRegistry* Next) noexcept
                : Previous(CliTypeRegistry())
            {
                CliTypeRegistry() = Next;
            }
            ~CliTypeRegistryScope() { CliTypeRegistry() = Previous; }
            CliTypeRegistryScope(const CliTypeRegistryScope&) = delete;
            CliTypeRegistryScope& operator=(const CliTypeRegistryScope&) = delete;
        };

        inline std::string JsonIntegerText(const FJsonValue& Value)
        {
            if (Value.IsUnsignedInteger())
                return std::to_string(Value.AsUnsignedInteger());
            return std::to_string(Value.AsInteger());
        }

        /** 结构化 JSON 入口以 double 存储浮点，long double 的 Schema 需标出该实际范围。 */
        inline FJsonValue LongDoubleJsonSchema()
        {
            FJsonValue::Object Schema;
            Schema.emplace("type", FJsonValue("number"));
            Schema.emplace("minimum", FJsonValue(-std::numeric_limits<double>::max()));
            Schema.emplace("maximum", FJsonValue(std::numeric_limits<double>::max()));
            return FJsonValue(std::move(Schema));
        }

        /** 把 JSON 标量还原成现有文本解析器能接受的词法。对象和数组保持 JSON 文本。 */
        inline std::string JsonScalarText(const FJsonValue& Value)
        {
            if (Value.IsString())
                return Value.AsString();
            if (Value.IsBoolean())
                return Value.AsBoolean() ? "true" : "false";
            if (Value.IsInteger())
                return JsonIntegerText(Value);
            return Value.Serialize();
        }
    }

    /** 命令参数。Flag 面向命令行，Name 对应原生形参，Format 可指定资源 ID 等输入格式。 */
    struct Parameter
    {
        std::string Flag;
        std::string Name;
        std::string Format{};
        ValueType Type = ValueType::String;
        std::vector<std::string> EnumValues{};
        bool Required = true;
        std::string Default{};
        /** 来自 @param 的说明。空字符串表示帮助里省略 description。 */
        std::string Description{};
    };

    /** 单条命令的生成描述。Category 与 Name 组成唯一键，Function 和 Origin 用于定位原生声明。 */
    struct Command
    {
        std::string Category;
        std::string Name;
        /** 首个 @param 之前的多行正文，首行用于命令列表。 */
        std::string Description;
        std::string Function;
        std::string Origin;
        std::vector<Parameter> Parameters;
        bool ReturnsVoid;
        /** 生成的适配入口按原生声明顺序接收参数。ReturnsVoid 为真时忽略返回字符串。 */
        InvocationResult (*Invoke)(const CommandContext&, std::span<const std::string>);
        ValueType ResultType = ValueType::String;
        std::vector<std::string> ResultEnumValues{};
        /** 按参数名接收 JSON 对象。结构化值使用反射 JSON，TypeRegistry 为空时返回明确错误。 */
        std::expected<FJsonValue, CommandError> (*InvokeJson)(const CommandContext&, const TypeRegistry*, const FJsonValue::Object&) = nullptr;
        std::expected<FJsonValue, CommandError> (*BuildInputSchema)(const TypeRegistry*) = nullptr;
        std::expected<FJsonValue, CommandError> (*BuildResultSchema)(const TypeRegistry*) = nullptr;
    };

    /** 每个宿主创建自己的注册表，启动时完成模块注册，随后用于列举、查询和执行。 */
    class CommandRegistry
    {
    public:
        /** 注册一条命令。键冲突时保留原条目并返回两个冲突来源。 */
        [[nodiscard]] RegistrationResult Add(Command Entry);

        /** 整批校验后一次发布。批内或与已有条目冲突时，注册表保持不变。 */
        [[nodiscard]] RegistrationResult Add(std::span<const Command> Entries);

        /** 参数从命令分类开始，省略程序名。返回进程退出码，末尾的 --json 选择结构化输出。 */
        int Run(std::span<const std::string_view> Arguments, const CommandContext& Context = {}) const;
        int Run(std::span<const std::string_view> Arguments, const CommandContext& Context,
                std::ostream& Out, std::ostream& Err) const;
        int Run(std::span<const std::string_view> Arguments, const CommandContext& Context,
                std::ostream& Out, std::ostream& Err, std::istream& In) const;

        /** 结构化参数和返回值使用的反射注册表。空指针会使结构化转换失败。 */
        void SetTypeRegistry(const TypeRegistry* Registry);

        [[nodiscard]] const Command* Find(std::string_view Category, std::string_view Name) const;
        /** 按分类和命令名稳定排序。指针在下一次 Add 之前有效。 */
        [[nodiscard]] std::vector<const Command*> All() const;
        /** 命令摘要数组，不含成功信封。Category 为空时返回全部。 */
        [[nodiscard]] FJsonValue ListJson(std::string_view Category = {}) const;
        [[nodiscard]] FJsonValue HelpJson(const Command& Entry) const;
        [[nodiscard]] std::expected<FJsonValue, CommandError> InvokeJson(std::string_view Category, std::string_view Name,
                                                                         const CommandContext& Context,
                                                                         const FJsonValue::Object& Input) const;

    private:
        std::map<std::pair<std::string, std::string>, Command> Commands;
        const TypeRegistry* Types = nullptr;
    };
} // namespace AgentEngine
