#include <AgentEngine/Core/Serialization/Json.h>

#include <cstdio>
#include <stdexcept>
#include <string>

namespace
{
    int Failures = 0;

    void Expect(bool Condition, const char* Message)
    {
        if (Condition)
            return;
        ++Failures;
        std::fprintf(stderr, "FAIL: %s\n", Message);
    }

    void ExpectParseError(std::string_view Text, const char* Message)
    {
        auto Result = AgentEngine::FJsonValue::Parse(Text);
        Expect(!Result.has_value(), Message);
    }
}

int main()
{
    using namespace AgentEngine;

    {
        auto Value = FJsonValue::Parse(R"({"b":[true,false,null,1,-2,3.5,4e2],"a":"x\n\u4e2d\ud83d\ude00"})");
        Expect(Value.has_value(), "valid JSON parses");
        if (Value)
        {
            Expect(Value->IsObject(), "top-level object");
            const auto& Object = Value->AsObject();
            Expect(Object.size() == 2, "object has two keys");
            Expect(Object.at("b").IsArray() && Object.at("b").AsArray().size() == 7, "array length");
            Expect(Object.at("b").AsArray()[0].AsBoolean(), "boolean true");
            Expect(Object.at("b").AsArray()[2].IsNull(), "null value");
            Expect(Object.at("b").AsArray()[3].IsInteger(), "integer token stays integer");
            Expect(Object.at("b").AsArray()[4].AsInteger() == -2, "negative integer");
            Expect(Object.at("b").AsArray()[5].IsNumber() && !Object.at("b").AsArray()[5].IsInteger(),
                   "fraction token is number");
            Expect(Object.at("b").AsArray()[6].AsNumber() == 400.0, "exponent token");
            Expect(Object.at("a").AsString() == "x\n中😀", "escape and surrogate pair decoding");
        }
    }

    {
        FJsonValue::Object Object;
        Object.emplace("z", FJsonValue(1));
        Object.emplace("a", FJsonValue("text"));
        FJsonValue Value(std::move(Object));
        Expect(Value.Serialize() == R"({"a":"text","z":1})", "compact serialization sorts object keys");
        Expect(Value.Serialize(true) == "{\n  \"a\": \"text\",\n  \"z\": 1\n}",
               "pretty serialization is deterministic");
        Expect(FJsonValue(1.5).Serialize() == "1.5", "floating serialization");
        Expect(FJsonValue(2.0).Serialize() == "2.0", "integral double keeps floating syntax");
        Expect(FJsonValue("a\"\\\n").Serialize() == R"("a\"\\\n")", "string escaping");
    }

    {
        const std::string Text = R"({"array":[1,2,{"nested":"yes"}],"empty":{},"none":[]})";
        auto Parsed = FJsonValue::Parse(Text);
        Expect(Parsed.has_value(), "nested JSON parses");
        if (Parsed)
            Expect(Parsed->Serialize() == Text, "serialization round-trips canonical JSON");
    }

    {
        auto Integer = FJsonValue::Parse("9223372036854775807");
        Expect(Integer && Integer->IsInteger() &&
               Integer->AsInteger() == 9223372036854775807LL, "max int64 parses as integer");
        auto Overflow = FJsonValue::Parse("9223372036854775808");
        Expect(Overflow && Overflow->IsInteger() && Overflow->IsUnsignedInteger() &&
               Overflow->AsUnsignedInteger() == 9223372036854775808ULL,
               "integer above int64 stays an exact unsigned integer");
        auto MaxUnsigned = FJsonValue::Parse("18446744073709551615");
        Expect(MaxUnsigned && MaxUnsigned->IsUnsignedInteger() &&
               MaxUnsigned->AsUnsignedInteger() == 18446744073709551615ULL &&
               MaxUnsigned->Serialize() == "18446744073709551615",
               "max uint64 round-trips without precision loss");
        auto TooLarge = FJsonValue::Parse("18446744073709551616");
        Expect(!TooLarge.has_value() && TooLarge.error().find("integer is out of range") != std::string::npos,
               "integer above uint64 is rejected instead of falling back to double");
        auto TooSmall = FJsonValue::Parse("-9223372036854775809");
        Expect(!TooSmall.has_value() && TooSmall.error().find("integer is out of range") != std::string::npos,
               "integer below int64 is rejected instead of falling back to double");
        auto LeadingZero = FJsonValue::Parse("01");
        Expect(!LeadingZero.has_value(), "leading zero is rejected");
        auto Trailing = FJsonValue::Parse("1 2");
        Expect(!Trailing.has_value(), "trailing data is rejected");
    }

    ExpectParseError("", "empty input rejected");
    ExpectParseError("{", "unterminated object rejected");
    ExpectParseError("[1,]", "trailing comma rejected");
    ExpectParseError(R"({"a":1,"a":2})", "duplicate object key rejected");
    ExpectParseError("\"bad\\x\"", "unknown escape rejected");
    ExpectParseError("\"line\nbreak\"", "unescaped control character rejected");
    ExpectParseError("1e9999", "out-of-range number rejected");
    {
        auto Underflow = FJsonValue::Parse("1e-400");
        Expect(Underflow && Underflow->IsNumber() && Underflow->AsNumber() == 0.0,
               "legal underflow parses to zero");
        auto NegativeUnderflow = FJsonValue::Parse("-1e-400");
        Expect(NegativeUnderflow && NegativeUnderflow->IsNumber() &&
               NegativeUnderflow->AsNumber() == 0.0, "negative legal underflow parses to zero");
    }
    ExpectParseError("\"\xC3\x28\"", "invalid raw UTF-8 rejected");
    ExpectParseError("\"\xFF\"", "truncated UTF-8 lead byte rejected");
    {
        auto ValidUtf8 = FJsonValue::Parse("\"\xE4\xB8\xAD\"");
        Expect(ValidUtf8 && ValidUtf8->AsString() == "中", "valid raw UTF-8 accepted");
    }
    ExpectParseError("nul", "bad literal rejected");
    ExpectParseError("\"\\ud800\"", "unpaired high surrogate rejected");
    ExpectParseError(std::string(600, '[') + std::string(600, ']'), "excessive nesting rejected");

    {
        FJsonValue Value;
        Expect(Value.IsNull(), "default value is null");
        bool bThrew = false;
        try
        {
            (void)Value.AsString();
        }
        catch (const std::logic_error&)
        {
            bThrew = true;
        }
        Expect(bThrew, "wrong accessor throws logic_error");
    }

    return Failures == 0 ? 0 : 1;
}
