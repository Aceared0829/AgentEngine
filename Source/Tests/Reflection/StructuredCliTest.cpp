#include "StructuredCli.h"

#include <AgentEngine/CLI/Registry.h>

#include <iostream>
#include <sstream>
#include <string>
#include <vector>

AgentEngine::RegistrationResult RegisterAgentStructuredCliTestsTypes(AgentEngine::TypeRegistry& Registry);
AgentEngine::RegistrationResult RegisterAgentStructuredCliTestsCLI(AgentEngine::CommandRegistry& Registry);

#define CHECK(Condition) do { if (!(Condition)) { std::cerr << #Condition << '\n'; return 1; } } while (false)

namespace
{
    AgentEngine::FJsonValue Parse(const std::string& Output)
    {
        auto Parsed = AgentEngine::FJsonValue::Parse(Output.substr(0, Output.find_last_not_of('\n') + 1));
        if (!Parsed)
            return AgentEngine::FJsonValue(Parsed.error());
        return std::move(*Parsed);
    }
}

int main()
{
    AgentEngine::TypeRegistry Types;
    CHECK(RegisterAgentStructuredCliTestsTypes(Types));
    AgentEngine::CommandRegistry Registry;
    Registry.SetTypeRegistry(&Types);
    CHECK(Registry.Add(std::vector<AgentEngine::Command>{}));
    CHECK(RegisterAgentStructuredCliTestsCLI(Registry));
    CHECK(Registry.Find("struct", "save") != nullptr);
    CHECK(Registry.Find("struct", "sum") != nullptr);

    const AgentEngine::Command* Save = Registry.Find("struct", "save");
    CHECK(Save != nullptr && Save->InvokeJson != nullptr && Save->BuildInputSchema != nullptr &&
          Save->BuildResultSchema != nullptr);
    auto InputSchema = Save->BuildInputSchema(&Types);
    CHECK(InputSchema && InputSchema->AsObject().at("type").AsString() == "object");
    CHECK(InputSchema->AsObject().at("properties").AsObject().contains("Config"));
    CHECK(InputSchema->AsObject().contains("$defs"));
    const auto& ConfigSchema = InputSchema->AsObject().at("properties").AsObject().at("Config").AsObject();
    CHECK(ConfigSchema.contains("$ref"));
    CHECK(!ConfigSchema.contains("$defs"));
    CHECK(ConfigSchema.at("description").AsString().find("配置对象。") != std::string::npos);
    auto ResultSchema = Save->BuildResultSchema(&Types);
    CHECK(ResultSchema && ResultSchema->AsObject().at("type").AsString() == "string");

    std::ostringstream Out, Err;
    CHECK(Registry.Run(std::vector<std::string_view>{"commands", "help", "struct", "save", "--json"}, {}, Out, Err) == 0);
    auto Help = Parse(Out.str());
    CHECK(Help.IsObject());
    CHECK(Help.AsObject().at("result").AsObject().at("description").AsString() == "保存配置。\n第二行。");
    const auto& Parameters = Help.AsObject().at("result").AsObject().at("parameters").AsArray();
    CHECK(Parameters.size() == 2);
    const AgentEngine::FJsonValue* Config = nullptr;
    const AgentEngine::FJsonValue* Note = nullptr;
    for (const auto& Parameter : Parameters)
    {
        if (Parameter.AsObject().at("parameter").AsString() == "Config")
            Config = &Parameter;
        if (Parameter.AsObject().at("parameter").AsString() == "Note")
            Note = &Parameter;
    }
    CHECK(Config != nullptr && Note != nullptr);
    CHECK(Config->AsObject().at("type").AsString() == "json");
    CHECK(Config->AsObject().at("description").AsString().find("配置对象。") != std::string::npos);
    CHECK(Config->AsObject().at("description").AsString().find("续行。") != std::string::npos);
    CHECK(Note->AsObject().at("description").AsString() == "备注。");
    CHECK(Help.AsObject().at("result").AsObject().at("resultSchema").AsObject().at("type").AsString() == "string");

    Out.str("");
    Err.str("");
    CHECK(Registry.Run(std::vector<std::string_view>{
        "struct", "save", "--config", R"({"Count":2,"Name":"b"})", "--note", "z", "--json"}, {}, Out, Err) == 0);
    CHECK(Parse(Out.str()).AsObject().at("result").AsString() == "b:2:z");

    Out.str("");
    CHECK(Registry.Run(std::vector<std::string_view>{"struct", "save", "--json"}, {}, Out, Err) == 0);
    CHECK(Parse(Out.str()).AsObject().at("result").AsString() == "a:4:hi");

    Out.str("");
    CHECK(Registry.Run(std::vector<std::string_view>{
        "struct", "sum", "--values", "[1,2,3]", "--json"}, {}, Out, Err) == 0);
    CHECK(Parse(Out.str()).AsObject().at("result").AsInteger() == 6);

    AgentEngine::FJsonValue::Object SumInput;
    SumInput.emplace("Values", AgentEngine::FJsonValue(AgentEngine::FJsonValue::Array{
        AgentEngine::FJsonValue(std::int64_t{1}), AgentEngine::FJsonValue(std::int64_t{2}), AgentEngine::FJsonValue(std::int64_t{4})}));
    auto Summed = Registry.InvokeJson("struct", "sum", {}, SumInput);
    CHECK(Summed && Summed->AsInteger() == 7);

    AgentEngine::FJsonValue::Object UnknownInput = SumInput;
    UnknownInput.emplace("Bogus", AgentEngine::FJsonValue(std::int64_t{1}));
    auto Unknown = Registry.InvokeJson("struct", "sum", {}, UnknownInput);
    CHECK(!Unknown && Unknown.error().Kind == AgentEngine::CommandErrorKind::UnknownOption);
    CHECK(Unknown.error().Flag == "Bogus");
    auto MissingParameter = Registry.InvokeJson("struct", "sum", {}, AgentEngine::FJsonValue::Object{});
    CHECK(!MissingParameter && MissingParameter.error().Kind == AgentEngine::CommandErrorKind::MissingParameter);
    CHECK(MissingParameter.error().Flag == "Values");

    AgentEngine::FJsonValue::Object WrongType;
    WrongType.emplace("Config", AgentEngine::FJsonValue(AgentEngine::FJsonValue::Object{
        {"Count", AgentEngine::FJsonValue(std::int64_t{1})}, {"Name", AgentEngine::FJsonValue("a")}}));
    WrongType.emplace("Note", AgentEngine::FJsonValue(std::int64_t{7}));
    auto StrictType = Registry.InvokeJson("struct", "save", {}, WrongType);
    CHECK(!StrictType && StrictType.error().Kind == AgentEngine::CommandErrorKind::InvalidValue);
    CHECK(StrictType.error().Message.find("Expected string value") != std::string::npos);

    Out.str("");
    CHECK(Registry.Run(std::vector<std::string_view>{
        "struct", "sum", "--input-json", R"({"Values":[1],"Bogus":1})", "--json"}, {}, Out, Err) == 2);
    CHECK(Parse(Out.str()).AsObject().at("error").AsObject().at("code").AsString() == "UNKNOWN_OPTION");
    Out.str("");
    CHECK(Registry.Run(std::vector<std::string_view>{
        "struct", "sum", "--input-json", "{}", "--json"}, {}, Out, Err) == 2);
    CHECK(Parse(Out.str()).AsObject().at("error").AsObject().at("parameter").AsString() == "Values");

    Out.str("");
    CHECK(Registry.Run(std::vector<std::string_view>{
        "struct", "sum", "--input-json", R"({"Values":[5,5]})", "--json"}, {}, Out, Err) == 0);
    CHECK(Parse(Out.str()).AsObject().at("result").AsInteger() == 10);

    std::istringstream Input(R"({"Values":[8]})");
    Out.str("");
    CHECK(Registry.Run(std::vector<std::string_view>{"struct", "sum", "--input-json", "-", "--json"}, {}, Out, Err, Input) == 0);
    CHECK(Parse(Out.str()).AsObject().at("result").AsInteger() == 8);

    Out.str("");
    CHECK(Registry.Run(std::vector<std::string_view>{
        "struct", "sum", "--input-json", R"({"Values":[1]})", "--values", "[2]", "--json"}, {}, Out, Err) == 2);
    CHECK(Parse(Out.str()).AsObject().at("error").AsObject().at("code").AsString() == "INVALID_USAGE");

    Out.str("");
    CHECK(Registry.Run(std::vector<std::string_view>{"struct", "pick", "--value", "null", "--json"}, {}, Out, Err) == 0);
    CHECK(Parse(Out.str()).AsObject().at("result").IsNull());

    Out.str("");
    CHECK(Registry.Run(std::vector<std::string_view>{
        "struct", "tag", "--value", "\"red\"", "--json"}, {}, Out, Err) == 0);
    CHECK(Parse(Out.str()).AsObject().at("result").AsString() == "red");
    Out.str("");
    CHECK(Registry.Run(std::vector<std::string_view>{"struct", "tag", "--value", "9", "--json"}, {}, Out, Err) == 0);
    CHECK(Parse(Out.str()).AsObject().at("result").AsInteger() == 9);

    Out.str("");
    CHECK(Registry.Run(std::vector<std::string_view>{
        "struct", "channels", "--values", R"({"Left":2,"Right":3})", "--json"}, {}, Out, Err) == 0);
    CHECK(Parse(Out.str()).AsObject().at("result").AsInteger() == 5);

    Out.str("");
    CHECK(Registry.Run(std::vector<std::string_view>{"struct", "bytes", "--bytes", "\"AQID\"", "--json"}, {}, Out, Err) == 0);
    CHECK(Parse(Out.str()).AsObject().at("result").AsString() == "AQID");

    Out.str("");
    CHECK(Registry.Run(std::vector<std::string_view>{"struct", "wide", "--json"}, {}, Out, Err) == 0);
    CHECK(Parse(Out.str()).AsObject().at("result").IsUnsignedInteger());
    CHECK(Parse(Out.str()).AsObject().at("result").AsUnsignedInteger() == UINT64_MAX);
    Out.str("");
    CHECK(Registry.Run(std::vector<std::string_view>{"--json", "struct", "wide", "--input-json", "{}"}, {}, Out, Err) == 0);
    CHECK(Parse(Out.str()).AsObject().at("result").AsUnsignedInteger() == UINT64_MAX);

    const AgentEngine::Command* LongDouble = Registry.Find("struct", "long-double");
    CHECK(LongDouble != nullptr && LongDouble->BuildInputSchema != nullptr && LongDouble->BuildResultSchema != nullptr);
    auto LongDoubleInput = LongDouble->BuildInputSchema(&Types);
    auto LongDoubleResult = LongDouble->BuildResultSchema(&Types);
    CHECK(LongDoubleInput && LongDoubleInput->AsObject().at("properties").AsObject().at("Value").AsObject().at("type").AsString() == "number");
    CHECK(LongDoubleInput->AsObject().at("properties").AsObject().at("Value").AsObject().at("minimum").AsNumber() ==
          -std::numeric_limits<double>::max());
    CHECK(LongDoubleInput->AsObject().at("properties").AsObject().at("Value").AsObject().at("maximum").AsNumber() ==
          std::numeric_limits<double>::max());
    CHECK(LongDoubleResult && LongDoubleResult->AsObject().at("maximum").AsNumber() == std::numeric_limits<double>::max());
    Out.str("");
    CHECK(Registry.Run(std::vector<std::string_view>{
        "struct", "long-double", "--input-json", R"({"Value":1e308})", "--json"}, {}, Out, Err) == 0);
    CHECK(Parse(Out.str()).AsObject().at("result").AsNumber() == 1e308);
    Out.str("");
    CHECK(Registry.Run(std::vector<std::string_view>{
        "struct", "long-double", "--input-json", R"({"Value":1e309})", "--json"}, {}, Out, Err) == 4);
    CHECK(Parse(Out.str()).AsObject().at("error").AsObject().at("code").AsString() == "INVALID_VALUE");

    if constexpr (std::numeric_limits<long double>::max_exponent > std::numeric_limits<double>::max_exponent)
    {
        Out.str("");
        CHECK(Registry.Run(std::vector<std::string_view>{"struct", "wide-long-double", "--json"}, {}, Out, Err) == 4);
        CHECK(Parse(Out.str()).AsObject().at("ok").AsBoolean() == false);
        CHECK(Parse(Out.str()).AsObject().at("error").AsObject().at("code").AsString() == "INVALID_VALUE");
        Out.str("");
        CHECK(Registry.Run(std::vector<std::string_view>{
            "struct", "wide-long-double", "--input-json", "{}", "--json"}, {}, Out, Err) == 4);
        CHECK(Parse(Out.str()).AsObject().at("ok").AsBoolean() == false);
        CHECK(Parse(Out.str()).AsObject().at("error").AsObject().at("code").AsString() == "INVALID_VALUE");
        Out.str("");
        CHECK(Registry.Run(std::vector<std::string_view>{
            "struct", "long-double", "--value", "1e309", "--json"}, {}, Out, Err) == 4);
        CHECK(Parse(Out.str()).AsObject().at("error").AsObject().at("code").AsString() == "INVALID_VALUE");
        Out.str("");
        CHECK(Registry.Run(std::vector<std::string_view>{"struct", "long-double", "--value", "1e309"}, {}, Out, Err) == 0);
        auto Wide = Registry.InvokeJson("struct", "wide-long-double", {}, {});
        CHECK(!Wide && Wide.error().Kind == AgentEngine::CommandErrorKind::InvalidValue);
    }

    Registry.SetTypeRegistry(nullptr);
    auto Missing = Registry.InvokeJson("struct", "sum", {}, SumInput);
    CHECK(!Missing && Missing.error().Message.find("Type registry is not set") != std::string::npos);
    Out.str("");
    CHECK(Registry.Run(std::vector<std::string_view>{"struct", "sum", "--values", "[1]", "--json"}, {}, Out, Err) == 4);
    CHECK(Parse(Out.str()).AsObject().at("error").AsObject().at("code").AsString() == "INVALID_VALUE");
    auto Schema = Registry.Find("struct", "sum")->BuildInputSchema(nullptr);
    CHECK(!Schema && Schema.error().Message.find("Type registry is not set") != std::string::npos);
    return 0;
}
