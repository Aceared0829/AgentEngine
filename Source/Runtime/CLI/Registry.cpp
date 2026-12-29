#include <AgentEngine/CLI/Registry.h>

#include <algorithm>
#include <iostream>


namespace
{
    std::string Quote(std::string_view Text)
    {
        constexpr char Hex[] = "0123456789abcdef";
        std::string Result = "\"";
        for (unsigned char C : Text)
        {
            if (C < 32)
            {
                Result += "\\u00";
                Result += Hex[C >> 4];
                Result += Hex[C & 15];
            }
            else
            {
                if (C == '"' || C == '\\')
                    Result += '\\';
                Result += static_cast<char>(C);
            }
        }
        return Result + '"';
    }

    std::string Identity(const AgentEngine::Command &Entry)
    {
        return R"({"category":)" + Quote(Entry.Category) + R"(,"name":)" + Quote(Entry.Name);
    }

    const char* TypeName(AgentEngine::ValueType Type)
    {
        using enum AgentEngine::ValueType;
        switch (Type)
        {
            case Boolean: return "boolean";
            case Integer: return "integer";
            case Number: return "number";
            case Enum:
            case Object:
            case String: return "string";
        }
        return "string";
    }

    std::string EnumList(const std::vector<std::string>& Values)
    {
        std::string Result = "[";
        for (const auto& Value : Values)
        {
            if (Result.size() > 1)
                Result += ',';
            Result += Quote(Value);
        }
        return Result + "]";
    }

    std::string Help(const AgentEngine::Command &Entry)
    {
        auto Result =
            Identity(Entry) + R"(,"description":)" + Quote(Entry.Description) + R"(,"parameters":[)";
        for (const auto &Param : Entry.Parameters)
        {
            if (Result.back() != '[')
                Result += ',';
            Result += R"({"flag":)" + Quote(Param.Flag) + R"(,"parameter":)" + Quote(Param.Name) +
                      R"(,"type":)" + Quote(TypeName(Param.Type)) + R"(,"required":)" +
                      (Param.Required ? "true" : "false");
            if (!Param.Format.empty())
                Result += R"(,"format":)" + Quote(Param.Format);
            if (Param.Type == AgentEngine::ValueType::Enum)
                Result += R"(,"enum":)" + EnumList(Param.EnumValues);
            if (!Param.Required)
                Result += R"(,"default":)" + Quote(Param.Default);
            Result += '}';
        }
        Result += R"(],"resultSchema":{"type":)" + Quote(Entry.ReturnsVoid ? "null" : TypeName(Entry.ResultType));
        if (!Entry.ReturnsVoid && Entry.ResultType == AgentEngine::ValueType::Enum)
            Result += R"(,"enum":)" + EnumList(Entry.ResultEnumValues);
        return Result + "}}";
    }
} // namespace

namespace AgentEngine
{
    RegistrationResult CommandRegistry::Add(Command Entry)
    {
        return Add(std::span<const Command>(&Entry, 1));
    }

    RegistrationResult CommandRegistry::Add(std::span<const Command> Entries)
    {
        auto Pending = Commands;
        for (const auto& Entry : Entries)
        {
            auto Key = std::pair{Entry.Category, Entry.Name};
            auto [Existing, Added] = Pending.try_emplace(Key, Entry);
            if (!Added)
                return std::unexpected("Duplicate command " + Key.first + " " + Key.second + " at " +
                                         Existing->second.Origin + " and " + Entry.Origin);
        }
        Commands = std::move(Pending);
        return {};
    }

    int CommandRegistry::Run(std::span<const std::string_view> Args, const CommandContext& Context) const
    {
        return Run(Args, Context, std::cout, std::cerr);
    }

    int CommandRegistry::Run(std::span<const std::string_view> Args, const CommandContext& Context,
                             std::ostream& Out, std::ostream& Err) const
    {
        // 只在选项位置消费 --json，紧随业务选项的值按原文传递。
        bool Json = !Args.empty() && Args.front() == "--json";
        if (Json)
            Args = Args.subspan(1);
        if (!Args.empty() && Args.back() == "--json" && Args.size() % 2 == 1)
        {
            Args = Args.first(Args.size() - 1);
            Json = true;
        }

        auto Fail = [&](int Exit, std::string_view Code, std::string_view Message,
                           std::string_view Parameter = "") {
            if (Json)
            {
                Out << R"({"schemaVersion":1,"ok":false,"error":{"code":)" << Quote(Code)
                          << R"(,"message":)" << Quote(Message);
                if (!Parameter.empty())
                    Out << R"(,"parameter":)" << Quote(Parameter);
                Out << "}}\n";
            }
            else
                Err << Message << " " << Parameter << '\n';
            return Exit;
        };
        auto Success = [&](const std::string &Output, AgentEngine::ValueType Type = AgentEngine::ValueType::String,
                           bool ReturnsVoid = false, bool Encoded = false) {
            if (Json)
            {
                std::string JsonOutput = Output;
                if (ReturnsVoid)
                    JsonOutput = "null";
                else if (!Encoded && (Type == AgentEngine::ValueType::String || Type == AgentEngine::ValueType::Enum))
                    JsonOutput = Quote(Output);
                Out << R"({"schemaVersion":1,"ok":true,"result":)" << JsonOutput << "}\n";
            }
            else
                Out << Output << '\n';
            return 0;
        };

        if (Args.size() < 2)
            return Fail(2, "INVALID_USAGE", "Expected commands list, commands help or <category> <name>");

        if (Args[0] == "commands" && Args[1] == "list")
        {
            if (Args.size() != 2 && !(Args.size() == 4 && Args[2] == "--category"))
                return Fail(2, "INVALID_USAGE", "Expected commands list [--category NAME]");
            std::string Output = Json ? "[" : "";
            for (const auto &[Key, Entry] : Commands)
            {
                if (Args.size() == 4 && Entry.Category != Args[3])
                    continue;
                auto Summary = Entry.Description.substr(0, Entry.Description.find('\n'));
                if (Json)
                {
                    if (Output.size() > 1)
                        Output += ',';
                    Output += Identity(Entry) + R"(,"summary":)" + Quote(Summary) + "}";
                }
                else
                {
                    if (!Output.empty())
                        Output += '\n';
                    Output += Entry.Category + " " + Entry.Name + "  " + Summary;
                }
            }
            return Success(Json ? Output + "]" : Output, AgentEngine::ValueType::String, false, Json);
        }

        const bool ShowHelp = Args[0] == "commands";
        if (ShowHelp)
        {
            if (Args[1] != "help" || Args.size() != 4)
                return Fail(2, "INVALID_USAGE", "Expected commands help CATEGORY NAME");
            Args = Args.subspan(2);
        }
        auto Found = Commands.find({std::string(Args[0]), std::string(Args[1])});
        if (Found == Commands.end())
            return Fail(3, "UNKNOWN_COMMAND", "Unknown command");
        const auto &Entry = Found->second;
        if (ShowHelp)
        {
            if (Json)
                return Success(Help(Entry), AgentEngine::ValueType::String, false, true);
            auto Usage = Entry.Category + " " + Entry.Name;
            for (const auto &Param : Entry.Parameters)
                Usage += Param.Required ? " " + Param.Flag + " <string>" : " [" + Param.Flag + " <string>]";
            return Success(Usage + "\n" + Entry.Description, AgentEngine::ValueType::String, false, true);
        }

        std::vector<std::string> Values(Entry.Parameters.size());
        std::vector<bool> Seen(Values.size());
        for (size_t I = 2; I < Args.size(); I += 2)
        {
            auto It = std::ranges::find(Entry.Parameters, Args[I], &Parameter::Flag);
            if (It == Entry.Parameters.end())
                return Fail(2, "UNKNOWN_OPTION", "Unknown option", Args[I]);
            auto Index = It - Entry.Parameters.begin();
            if (Seen[Index])
                return Fail(2, "DUPLICATE_PARAMETER", "Duplicate parameter", Args[I]);
            if (I + 1 == Args.size())
                return Fail(2, "MISSING_PARAMETER", "Missing value", Args[I]);
            Seen[Index] = true;
            Values[Index] = Args[I + 1];
        }
        for (size_t I = 0; I < Seen.size(); ++I)
        {
            if (Seen[I])
                continue;
            if (Entry.Parameters[I].Required)
                return Fail(2, "MISSING_PARAMETER", "Missing required option", Entry.Parameters[I].Flag);
            Values[I] = Entry.Parameters[I].Default;
        }

        auto Result = Entry.Invoke(Context, Values);
        if (!Result)
        {
            if (Result.error().Kind == AgentEngine::CommandErrorKind::InvalidValue)
                return Fail(4, "INVALID_VALUE", Result.error().Message, Result.error().Flag);
            if (Result.error().Kind == AgentEngine::CommandErrorKind::ObjectNotFound)
                return Fail(4, "OBJECT_NOT_FOUND", Result.error().Message, Result.error().Flag);
            // 兼容旧宿主：未设置 Kind 但带选项名的错误沿用对象解析失败语义。
            if (Result.error().Kind == AgentEngine::CommandErrorKind::Business && !Result.error().Flag.empty())
                return Fail(4, "OBJECT_NOT_FOUND", Result.error().Message, Result.error().Flag);
            return Fail(5, "COMMAND_FAILED", Result.error().Message);
        }
        return Success(*Result, Entry.ResultType, Entry.ReturnsVoid);
    }
}
