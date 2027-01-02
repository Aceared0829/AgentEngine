#include <AgentEngine/Core/Serialization/Json.h>

#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <utility>

namespace AgentEngine
{
    namespace
    {
        constexpr int MaxNestingDepth = 512;

        [[noreturn]] void ThrowType(const char* Expected, const char* Actual)
        {
            throw std::logic_error(std::string("FJsonValue is ") + Actual + ", expected " + Expected);
        }

        const char* TypeName(FJsonValue::EType Type) noexcept
        {
            switch (Type)
            {
                case FJsonValue::EType::Null: return "null";
                case FJsonValue::EType::Boolean: return "boolean";
                case FJsonValue::EType::Integer: return "integer";
                case FJsonValue::EType::Number: return "number";
                case FJsonValue::EType::String: return "string";
                case FJsonValue::EType::Array: return "array";
                case FJsonValue::EType::Object: return "object";
            }
            return "unknown";
        }

        void AppendEscaped(std::string& Output, std::string_view Value)
        {
            static constexpr char Hex[] = "0123456789abcdef";
            Output.push_back('"');
            for (unsigned char Character : Value)
            {
                switch (Character)
                {
                    case '"': Output += "\\\""; break;
                    case '\\': Output += "\\\\"; break;
                    case '\b': Output += "\\b"; break;
                    case '\f': Output += "\\f"; break;
                    case '\n': Output += "\\n"; break;
                    case '\r': Output += "\\r"; break;
                    case '\t': Output += "\\t"; break;
                    default:
                        if (Character < 0x20)
                        {
                            Output += "\\u00";
                            Output.push_back(Hex[Character >> 4]);
                            Output.push_back(Hex[Character & 0x0f]);
                        }
                        else
                            Output.push_back(static_cast<char>(Character));
                        break;
                }
            }
            Output.push_back('"');
        }

        void AppendNumber(std::string& Output, double Value)
        {
            if (!std::isfinite(Value))
                throw std::runtime_error("FJsonValue cannot serialize a non-finite number");
            std::array<char, 64> Buffer{};
            const auto [End, Error] = std::to_chars(Buffer.data(), Buffer.data() + Buffer.size(), Value,
                                                    std::chars_format::general);
            if (Error != std::errc{} || End == Buffer.data())
                throw std::runtime_error("FJsonValue failed to format a number");
            std::string Text(Buffer.data(), End);
            if (Text.find_first_of(".eE") == std::string::npos)
                Text += ".0";
            Output += Text;
        }

        void SerializeValue(const FJsonValue& Value, std::string& Output, bool bPretty, int Depth);

        void AppendIndent(std::string& Output, int Depth)
        {
            Output.append(static_cast<std::size_t>(Depth) * 2, ' ');
        }

        void SerializeValue(const FJsonValue& Value, std::string& Output, bool bPretty, int Depth)
        {
            switch (Value.Type())
            {
                case FJsonValue::EType::Null:
                    Output += "null";
                    break;
                case FJsonValue::EType::Boolean:
                    Output += Value.AsBoolean() ? "true" : "false";
                    break;
                case FJsonValue::EType::Integer:
                    if (Value.IsUnsignedInteger())
                        Output += std::to_string(Value.AsUnsignedInteger());
                    else
                        Output += std::to_string(Value.AsInteger());
                    break;
                case FJsonValue::EType::Number:
                    AppendNumber(Output, Value.AsNumber());
                    break;
                case FJsonValue::EType::String:
                    AppendEscaped(Output, Value.AsString());
                    break;
                case FJsonValue::EType::Array:
                {
                    const auto& Array = Value.AsArray();
                    if (Array.empty())
                    {
                        Output += "[]";
                        break;
                    }
                    Output.push_back('[');
                    if (bPretty)
                        Output.push_back('\n');
                    for (std::size_t Index = 0; Index < Array.size(); ++Index)
                    {
                        if (bPretty)
                            AppendIndent(Output, Depth + 1);
                        SerializeValue(Array[Index], Output, bPretty, Depth + 1);
                        if (Index + 1 != Array.size())
                            Output.push_back(',');
                        if (bPretty)
                            Output.push_back('\n');
                    }
                    if (bPretty)
                        AppendIndent(Output, Depth);
                    Output.push_back(']');
                    break;
                }
                case FJsonValue::EType::Object:
                {
                    const auto& Object = Value.AsObject();
                    if (Object.empty())
                    {
                        Output += "{}";
                        break;
                    }
                    Output.push_back('{');
                    if (bPretty)
                        Output.push_back('\n');
                    std::size_t Index = 0;
                    for (const auto& [Key, Entry] : Object)
                    {
                        if (bPretty)
                            AppendIndent(Output, Depth + 1);
                        AppendEscaped(Output, Key);
                        Output.push_back(':');
                        if (bPretty)
                            Output.push_back(' ');
                        SerializeValue(Entry, Output, bPretty, Depth + 1);
                        if (++Index != Object.size())
                            Output.push_back(',');
                        if (bPretty)
                            Output.push_back('\n');
                    }
                    if (bPretty)
                        AppendIndent(Output, Depth);
                    Output.push_back('}');
                    break;
                }
            }
        }

        class FParser
        {
        public:
            explicit FParser(std::string_view InText) : Text(InText) {}

            std::expected<FJsonValue, std::string> Parse()
            {
                SkipWhitespace();
                auto Value = ParseValue(0);
                if (!Value)
                    return Value;
                SkipWhitespace();
                if (Pos != Text.size())
                    return Fail("unexpected trailing characters");
                return Value;
            }

        private:
            [[nodiscard]] bool AtEnd() const noexcept { return Pos >= Text.size(); }
            [[nodiscard]] char Peek() const noexcept { return AtEnd() ? '\0' : Text[Pos]; }

            void SkipWhitespace() noexcept
            {
                while (!AtEnd() && (Text[Pos] == ' ' || Text[Pos] == '\t' ||
                                    Text[Pos] == '\n' || Text[Pos] == '\r'))
                    ++Pos;
            }

            std::unexpected<std::string> Fail(const char* Message) const
            {
                return std::unexpected("JSON parse error at byte " + std::to_string(Pos) + ": " + Message);
            }

            std::expected<FJsonValue, std::string> ParseValue(int Depth)
            {
                if (AtEnd())
                    return Fail("expected a value");
                switch (Peek())
                {
                    case 'n': return ParseLiteral("null", FJsonValue(nullptr));
                    case 't': return ParseLiteral("true", FJsonValue(true));
                    case 'f': return ParseLiteral("false", FJsonValue(false));
                    case '"': return ParseString();
                    case '[': return ParseArray(Depth + 1);
                    case '{': return ParseObject(Depth + 1);
                    default:
                        if (Peek() == '-' || (Peek() >= '0' && Peek() <= '9'))
                            return ParseNumber();
                        return Fail("unexpected character");
                }
            }

            std::expected<FJsonValue, std::string> ParseLiteral(std::string_view Literal,
                                                                 const FJsonValue& Value)
            {
                if (Text.substr(Pos, Literal.size()) != Literal)
                    return Fail("invalid literal");
                Pos += Literal.size();
                return Value;
            }

            static bool IsHex(char Character) noexcept
            {
                return (Character >= '0' && Character <= '9') ||
                       (Character >= 'a' && Character <= 'f') ||
                       (Character >= 'A' && Character <= 'F');
            }

            static unsigned HexValue(char Character) noexcept
            {
                if (Character >= '0' && Character <= '9')
                    return static_cast<unsigned>(Character - '0');
                if (Character >= 'a' && Character <= 'f')
                    return static_cast<unsigned>(Character - 'a' + 10);
                return static_cast<unsigned>(Character - 'A' + 10);
            }

            bool ParseHex4(unsigned& Result) noexcept
            {
                if (Pos + 4 > Text.size())
                    return false;
                Result = 0;
                for (int Index = 0; Index < 4; ++Index)
                {
                    const char Character = Text[Pos + static_cast<std::size_t>(Index)];
                    if (!IsHex(Character))
                        return false;
                    Result = (Result << 4) | HexValue(Character);
                }
                Pos += 4;
                return true;
            }

            static void AppendUtf8(std::string& Output, unsigned CodePoint)
            {
                if (CodePoint <= 0x7f)
                    Output.push_back(static_cast<char>(CodePoint));
                else if (CodePoint <= 0x7ff)
                {
                    Output.push_back(static_cast<char>(0xc0 | (CodePoint >> 6)));
                    Output.push_back(static_cast<char>(0x80 | (CodePoint & 0x3f)));
                }
                else if (CodePoint <= 0xffff)
                {
                    Output.push_back(static_cast<char>(0xe0 | (CodePoint >> 12)));
                    Output.push_back(static_cast<char>(0x80 | ((CodePoint >> 6) & 0x3f)));
                    Output.push_back(static_cast<char>(0x80 | (CodePoint & 0x3f)));
                }
                else
                {
                    Output.push_back(static_cast<char>(0xf0 | (CodePoint >> 18)));
                    Output.push_back(static_cast<char>(0x80 | ((CodePoint >> 12) & 0x3f)));
                    Output.push_back(static_cast<char>(0x80 | ((CodePoint >> 6) & 0x3f)));
                    Output.push_back(static_cast<char>(0x80 | (CodePoint & 0x3f)));
                }
            }

            static std::size_t Utf8SequenceLength(unsigned char Lead) noexcept
            {
                if (Lead >= 0xc2 && Lead <= 0xdf)
                    return 2;
                if (Lead >= 0xe0 && Lead <= 0xef)
                    return 3;
                if (Lead >= 0xf0 && Lead <= 0xf4)
                    return 4;
                return 0;
            }

            std::expected<std::string, std::string> ParseStringText()
            {
                if (Peek() != '"')
                    return Fail("expected a string");
                ++Pos;
                std::string Result;
                while (!AtEnd())
                {
                    const unsigned char Character = static_cast<unsigned char>(Text[Pos++]);
                    if (Character == '"')
                        return Result;
                    if (Character < 0x20)
                        return Fail("unescaped control character in string");
                    if (Character != '\\')
                    {
                        if (Character < 0x80)
                        {
                            Result.push_back(static_cast<char>(Character));
                            continue;
                        }
                        // 原始字符串中的非 ASCII 字节必须是合法的 UTF-8 序列，拒绝过长编码、
                        // 代理区与超范围码点。
                        const std::size_t LeadPos = Pos - 1;
                        const std::size_t Length = Utf8SequenceLength(Character);
                        if (Length == 0 || Pos + (Length - 1) > Text.size())
                        {
                            Pos = LeadPos;
                            return Fail("invalid UTF-8 sequence in string");
                        }
                        bool bValid = true;
                        for (std::size_t Index = 1; Index < Length; ++Index)
                        {
                            const unsigned char Byte =
                                static_cast<unsigned char>(Text[LeadPos + Index]);
                            if (Index == 1)
                            {
                                unsigned char Minimum = 0x80;
                                unsigned char Maximum = 0xbf;
                                if (Character == 0xe0)
                                    Minimum = 0xa0;
                                else if (Character == 0xed)
                                    Maximum = 0x9f;
                                else if (Character == 0xf0)
                                    Minimum = 0x90;
                                else if (Character == 0xf4)
                                    Maximum = 0x8f;
                                if (Byte < Minimum || Byte > Maximum)
                                {
                                    bValid = false;
                                    break;
                                }
                            }
                            else if (Byte < 0x80 || Byte > 0xbf)
                            {
                                bValid = false;
                                break;
                            }
                        }
                        if (!bValid)
                        {
                            Pos = LeadPos;
                            return Fail("invalid UTF-8 sequence in string");
                        }
                        Result.append(Text.data() + LeadPos, Length);
                        Pos = LeadPos + Length;
                        continue;
                    }
                    if (AtEnd())
                        return Fail("unterminated escape sequence");
                    const char Escape = Text[Pos++];
                    switch (Escape)
                    {
                        case '"': Result.push_back('"'); break;
                        case '\\': Result.push_back('\\'); break;
                        case '/': Result.push_back('/'); break;
                        case 'b': Result.push_back('\b'); break;
                        case 'f': Result.push_back('\f'); break;
                        case 'n': Result.push_back('\n'); break;
                        case 'r': Result.push_back('\r'); break;
                        case 't': Result.push_back('\t'); break;
                        case 'u':
                        {
                            unsigned CodePoint = 0;
                            if (!ParseHex4(CodePoint))
                                return Fail("invalid unicode escape");
                            if (CodePoint >= 0xd800 && CodePoint <= 0xdbff)
                            {
                                if (Pos + 2 > Text.size() || Text[Pos] != '\\' || Text[Pos + 1] != 'u')
                                    return Fail("missing low surrogate");
                                Pos += 2;
                                unsigned Low = 0;
                                if (!ParseHex4(Low))
                                    return Fail("invalid low surrogate");
                                if (Low < 0xdc00 || Low > 0xdfff)
                                    return Fail("invalid low surrogate");
                                CodePoint = 0x10000 + ((CodePoint - 0xd800) << 10) + (Low - 0xdc00);
                            }
                            else if (CodePoint >= 0xdc00 && CodePoint <= 0xdfff)
                                return Fail("unexpected low surrogate");
                            AppendUtf8(Result, CodePoint);
                            break;
                        }
                        default:
                            return Fail("invalid escape character");
                    }
                }
                return Fail("unterminated string");
            }

            std::expected<FJsonValue, std::string> ParseString()
            {
                auto TextResult = ParseStringText();
                if (!TextResult)
                    return std::unexpected(TextResult.error());
                return FJsonValue(std::move(*TextResult));
            }

            static bool IsDigit(char Character) noexcept
            {
                return Character >= '0' && Character <= '9';
            }

            // 仅用于 from_chars 报告 out_of_range 时区分下溢与上溢：合法 JSON 数字若十进制
            // 数量级为负（绝对值 < 1），越界只可能是下溢到 0，而非溢出为无穷。
            static bool IsUnderflowOrZeroNumber(std::string_view NumberText) noexcept
            {
                std::size_t Index = 0;
                if (Index < NumberText.size() && NumberText[Index] == '-')
                    ++Index;
                const std::size_t IntegerStart = Index;
                while (Index < NumberText.size() && IsDigit(NumberText[Index]))
                    ++Index;
                const std::size_t IntegerLength = Index - IntegerStart;

                bool bHasNonZeroDigit = false;
                std::int64_t MagnitudeExponent = 0;
                if (IntegerLength > 0 && NumberText[IntegerStart] != '0')
                {
                    bHasNonZeroDigit = true;
                    MagnitudeExponent = static_cast<std::int64_t>(IntegerLength) - 1;
                }
                if (Index < NumberText.size() && NumberText[Index] == '.')
                {
                    ++Index;
                    std::int64_t FractionIndex = 0;
                    while (Index < NumberText.size() && IsDigit(NumberText[Index]))
                    {
                        if (!bHasNonZeroDigit && NumberText[Index] != '0')
                        {
                            bHasNonZeroDigit = true;
                            MagnitudeExponent = -FractionIndex - 1;
                        }
                        ++FractionIndex;
                        ++Index;
                    }
                }
                if (!bHasNonZeroDigit)
                    return true;

                std::int64_t ExplicitExponent = 0;
                if (Index < NumberText.size() &&
                    (NumberText[Index] == 'e' || NumberText[Index] == 'E'))
                {
                    ++Index;
                    bool bNegative = false;
                    if (Index < NumberText.size() &&
                        (NumberText[Index] == '+' || NumberText[Index] == '-'))
                    {
                        bNegative = NumberText[Index] == '-';
                        ++Index;
                    }
                    constexpr std::int64_t ExponentCap = 1'000'000;
                    while (Index < NumberText.size() && IsDigit(NumberText[Index]))
                    {
                        if (ExplicitExponent < ExponentCap)
                            ExplicitExponent = ExplicitExponent * 10 + (NumberText[Index] - '0');
                        ++Index;
                    }
                    if (bNegative)
                        ExplicitExponent = -ExplicitExponent;
                }
                return MagnitudeExponent + ExplicitExponent < 0;
            }

            std::expected<FJsonValue, std::string> ParseNumber()
            {
                const std::size_t Start = Pos;
                if (Peek() == '-')
                    ++Pos;
                if (AtEnd())
                    return Fail("incomplete number");
                if (Peek() == '0')
                    ++Pos;
                else if (Peek() >= '1' && Peek() <= '9')
                {
                    while (!AtEnd() && Peek() >= '0' && Peek() <= '9')
                        ++Pos;
                }
                else
                    return Fail("invalid number");

                bool bFloating = false;
                if (!AtEnd() && Peek() == '.')
                {
                    bFloating = true;
                    ++Pos;
                    if (AtEnd() || Peek() < '0' || Peek() > '9')
                        return Fail("invalid fraction");
                    while (!AtEnd() && Peek() >= '0' && Peek() <= '9')
                        ++Pos;
                }
                if (!AtEnd() && (Peek() == 'e' || Peek() == 'E'))
                {
                    bFloating = true;
                    ++Pos;
                    if (!AtEnd() && (Peek() == '+' || Peek() == '-'))
                        ++Pos;
                    if (AtEnd() || Peek() < '0' || Peek() > '9')
                        return Fail("invalid exponent");
                    while (!AtEnd() && Peek() >= '0' && Peek() <= '9')
                        ++Pos;
                }

                const std::string_view NumberText = Text.substr(Start, Pos - Start);
                if (!bFloating)
                {
                    std::int64_t Integer = 0;
                    const auto [End, Error] = std::from_chars(NumberText.data(),
                                                              NumberText.data() + NumberText.size(), Integer);
                    if (Error == std::errc{} && End == NumberText.data() + NumberText.size())
                        return FJsonValue(Integer);
                    if (NumberText.front() != '-')
                    {
                        std::uint64_t Unsigned = 0;
                        const auto [UnsignedEnd, UnsignedError] = std::from_chars(
                            NumberText.data(), NumberText.data() + NumberText.size(), Unsigned);
                        if (UnsignedError == std::errc{} && UnsignedEnd == NumberText.data() + NumberText.size())
                            return FJsonValue::FromUnsignedInteger(Unsigned);
                    }
                    return Fail("integer is out of range");
                }

                double Number = 0.0;
                const auto [End, Error] = std::from_chars(NumberText.data(),
                                                          NumberText.data() + NumberText.size(), Number,
                                                          std::chars_format::general);
                if (Error == std::errc{})
                {
                    if (End != NumberText.data() + NumberText.size() || !std::isfinite(Number))
                        return Fail("number is out of range");
                    return FJsonValue(Number);
                }
                if (Error == std::errc::result_out_of_range &&
                    End == NumberText.data() + NumberText.size() &&
                    IsUnderflowOrZeroNumber(NumberText))
                    return FJsonValue(0.0);
                return Fail("number is out of range");
            }

            std::expected<FJsonValue, std::string> ParseArray(int Depth)
            {
                if (Depth > MaxNestingDepth)
                    return Fail("nesting too deep");
                ++Pos; // [
                FJsonValue::Array Result;
                SkipWhitespace();
                if (Peek() == ']')
                {
                    ++Pos;
                    return FJsonValue(std::move(Result));
                }
                for (;;)
                {
                    SkipWhitespace();
                    auto Element = ParseValue(Depth);
                    if (!Element)
                        return Element;
                    Result.push_back(std::move(*Element));
                    SkipWhitespace();
                    if (Peek() == ',')
                    {
                        ++Pos;
                        continue;
                    }
                    if (Peek() == ']')
                    {
                        ++Pos;
                        return FJsonValue(std::move(Result));
                    }
                    return Fail("expected ',' or ']'");
                }
            }

            std::expected<FJsonValue, std::string> ParseObject(int Depth)
            {
                if (Depth > MaxNestingDepth)
                    return Fail("nesting too deep");
                ++Pos; // {
                FJsonValue::Object Result;
                SkipWhitespace();
                if (Peek() == '}')
                {
                    ++Pos;
                    return FJsonValue(std::move(Result));
                }
                for (;;)
                {
                    SkipWhitespace();
                    auto Key = ParseStringText();
                    if (!Key)
                        return std::unexpected(Key.error());
                    SkipWhitespace();
                    if (Peek() != ':')
                        return Fail("expected ':'");
                    ++Pos;
                    SkipWhitespace();
                    auto Value = ParseValue(Depth);
                    if (!Value)
                        return Value;
                    if (!Result.emplace(std::move(*Key), std::move(*Value)).second)
                        return Fail("duplicate object key");
                    SkipWhitespace();
                    if (Peek() == ',')
                    {
                        ++Pos;
                        continue;
                    }
                    if (Peek() == '}')
                    {
                        ++Pos;
                        return FJsonValue(std::move(Result));
                    }
                    return Fail("expected ',' or '}'");
                }
            }

            std::string_view Text;
            std::size_t Pos = 0;
        };
    }

    FJsonValue::EType FJsonValue::Type() const noexcept
    {
        switch (Data.index())
        {
            case 0: return EType::Null;
            case 1: return EType::Boolean;
            case 2:
            case 4: return EType::Integer;
            case 3: return EType::Number;
            case 5: return EType::String;
            case 6: return EType::Array;
            case 7: return EType::Object;
            default: return EType::Null;
        }
    }

    bool FJsonValue::AsBoolean() const
    {
        if (const auto* Value = std::get_if<bool>(&Data))
            return *Value;
        ThrowType("boolean", TypeName(Type()));
    }

    bool FJsonValue::IsUnsignedInteger() const noexcept
    {
        return std::holds_alternative<std::uint64_t>(Data);
    }

    std::int64_t FJsonValue::AsInteger() const
    {
        if (const auto* Value = std::get_if<std::int64_t>(&Data))
            return *Value;
        ThrowType("integer", TypeName(Type()));
    }

    std::uint64_t FJsonValue::AsUnsignedInteger() const
    {
        if (const auto* Value = std::get_if<std::uint64_t>(&Data))
            return *Value;
        if (const auto* Signed = std::get_if<std::int64_t>(&Data); Signed && *Signed >= 0)
            return static_cast<std::uint64_t>(*Signed);
        ThrowType("non-negative integer", TypeName(Type()));
    }

    double FJsonValue::AsNumber() const
    {
        if (const auto* Integer = std::get_if<std::int64_t>(&Data))
            return static_cast<double>(*Integer);
        if (const auto* Unsigned = std::get_if<std::uint64_t>(&Data))
            return static_cast<double>(*Unsigned);
        if (const auto* Number = std::get_if<double>(&Data))
            return *Number;
        ThrowType("number", TypeName(Type()));
    }

    const std::string& FJsonValue::AsString() const
    {
        if (const auto* Value = std::get_if<std::string>(&Data))
            return *Value;
        ThrowType("string", TypeName(Type()));
    }

    std::string& FJsonValue::AsString()
    {
        if (auto* Value = std::get_if<std::string>(&Data))
            return *Value;
        ThrowType("string", TypeName(Type()));
    }

    const FJsonValue::Array& FJsonValue::AsArray() const
    {
        if (const auto* Value = std::get_if<Array>(&Data))
            return *Value;
        ThrowType("array", TypeName(Type()));
    }

    FJsonValue::Array& FJsonValue::AsArray()
    {
        if (auto* Value = std::get_if<Array>(&Data))
            return *Value;
        ThrowType("array", TypeName(Type()));
    }

    const FJsonValue::Object& FJsonValue::AsObject() const
    {
        if (const auto* Value = std::get_if<Object>(&Data))
            return *Value;
        ThrowType("object", TypeName(Type()));
    }

    FJsonValue::Object& FJsonValue::AsObject()
    {
        if (auto* Value = std::get_if<Object>(&Data))
            return *Value;
        ThrowType("object", TypeName(Type()));
    }

    std::string FJsonValue::Serialize(bool bPretty) const
    {
        std::string Output;
        SerializeValue(*this, Output, bPretty, 0);
        return Output;
    }

    std::expected<FJsonValue, std::string> FJsonValue::Parse(std::string_view Text)
    {
        return FParser(Text).Parse();
    }

    FJsonValue FJsonValue::FromUnsignedInteger(std::uint64_t Value)
    {
        if (Value <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
            return FJsonValue(static_cast<std::int64_t>(Value));
        FJsonValue Result;
        Result.Data = Value;
        return Result;
    }
}
