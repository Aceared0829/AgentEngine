#include <AgentEngine/CLI/Registry.h>

#include <algorithm>
#include <iostream>
#include <iterator>


namespace
{
    const char* TypeName(AgentEngine::ValueType Type)
    {
        using enum AgentEngine::ValueType;
        switch (Type)
        {
            case Boolean: return "boolean";
            case Integer: return "integer";
            case Number: return "number";
            case Structured: return "json";
            case Enum:
            case Object:
            case String: return "string";
        }
        return "string";
    }

    AgentEngine::FJsonValue EnumValues(const std::vector<std::string>& Values)
    {
        AgentEngine::FJsonValue::Array Items;
        Items.reserve(Values.size());
        for (const auto& Value : Values)
            Items.emplace_back(Value);
        return AgentEngine::FJsonValue(std::move(Items));
    }

    std::expected<AgentEngine::FJsonValue, AgentEngine::CommandError> ResultValue(
        const std::string& Output, AgentEngine::ValueType Type, bool ReturnsVoid)
    {
        if (ReturnsVoid)
            return AgentEngine::FJsonValue(nullptr);
        if (Type == AgentEngine::ValueType::Boolean)
            return AgentEngine::FJsonValue(Output == "true");
        if (Type == AgentEngine::ValueType::Integer || Type == AgentEngine::ValueType::Number ||
            Type == AgentEngine::ValueType::Structured)
        {
            if (Output == "null")
                return AgentEngine::FJsonValue(nullptr);
            auto Parsed = AgentEngine::FJsonValue::Parse(Output);
            if (!Parsed)
                return std::unexpected(AgentEngine::CommandError{{}, std::move(Parsed.error()),
                                                                 AgentEngine::CommandErrorKind::InvalidValue});
            if (Type == AgentEngine::ValueType::Integer && !Parsed->IsInteger())
                return std::unexpected(AgentEngine::CommandError{{}, "Result cannot be represented as JSON integer",
                                                                 AgentEngine::CommandErrorKind::InvalidValue});
            if (Type == AgentEngine::ValueType::Number && !Parsed->IsInteger() && !Parsed->IsNumber())
                return std::unexpected(AgentEngine::CommandError{{}, "Result cannot be represented as JSON number",
                                                                 AgentEngine::CommandErrorKind::InvalidValue});
            return std::move(*Parsed);
        }
        return AgentEngine::FJsonValue(Output);
    }

    std::string TextOf(const AgentEngine::FJsonValue& Value, const AgentEngine::Command& Entry)
    {
        if (Entry.ReturnsVoid)
            return {};
        if ((Entry.ResultType == AgentEngine::ValueType::String || Entry.ResultType == AgentEngine::ValueType::Enum) &&
            Value.IsString())
            return Value.AsString();
        if (Entry.ResultType == AgentEngine::ValueType::Boolean)
            return Value.IsBoolean() && Value.AsBoolean() ? "true" : "false";
        if ((Entry.ResultType == AgentEngine::ValueType::Integer || Entry.ResultType == AgentEngine::ValueType::Number) &&
            Value.IsInteger())
            return AgentEngine::Detail::JsonIntegerText(Value);
        return Value.Serialize();
    }

    std::string CliText(const AgentEngine::FJsonValue& Value, AgentEngine::ValueType Type)
    {
        if (Type == AgentEngine::ValueType::Structured)
            return Value.Serialize();
        return AgentEngine::Detail::JsonScalarText(Value);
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

    void CommandRegistry::SetTypeRegistry(const TypeRegistry* Registry)
    {
        Types = Registry;
    }

    const Command* CommandRegistry::Find(std::string_view Category, std::string_view Name) const
    {
        auto It = Commands.find({std::string(Category), std::string(Name)});
        return It == Commands.end() ? nullptr : &It->second;
    }

    std::vector<const Command*> CommandRegistry::All() const
    {
        std::vector<const Command*> Result;
        Result.reserve(Commands.size());
        for (const auto& [Key, Entry] : Commands)
        {
            (void)Key;
            Result.push_back(&Entry);
        }
        return Result;
    }

    FJsonValue CommandRegistry::ListJson(std::string_view Category) const
    {
        FJsonValue::Array Items;
        for (const auto& [Key, Entry] : Commands)
        {
            (void)Key;
            if (!Category.empty() && Entry.Category != Category)
                continue;
            auto Summary = Entry.Description.substr(0, Entry.Description.find('\n'));
            FJsonValue::Object Item;
            Item.emplace("category", Entry.Category);
            Item.emplace("name", Entry.Name);
            Item.emplace("summary", std::move(Summary));
            Items.emplace_back(std::move(Item));
        }
        return FJsonValue(std::move(Items));
    }

    FJsonValue CommandRegistry::HelpJson(const Command& Entry) const
    {
        FJsonValue::Object Root;
        Root.emplace("category", Entry.Category);
        Root.emplace("description", Entry.Description);
        Root.emplace("name", Entry.Name);
        FJsonValue::Array Parameters;
        for (const auto& Param : Entry.Parameters)
        {
            FJsonValue::Object Item;
            if (!Param.Required)
                Item.emplace("default", Param.Default);
            if (!Param.Description.empty())
                Item.emplace("description", Param.Description);
            if (Param.Type == ValueType::Enum)
                Item.emplace("enum", EnumValues(Param.EnumValues));
            Item.emplace("flag", Param.Flag);
            if (!Param.Format.empty())
                Item.emplace("format", Param.Format);
            Item.emplace("parameter", Param.Name);
            Item.emplace("required", Param.Required);
            Item.emplace("type", TypeName(Param.Type));
            Parameters.emplace_back(std::move(Item));
        }
        Root.emplace("parameters", FJsonValue(std::move(Parameters)));
        FJsonValue::Object ResultSchema;
        if (!Entry.ReturnsVoid && Entry.ResultType == ValueType::Enum)
            ResultSchema.emplace("enum", EnumValues(Entry.ResultEnumValues));
        ResultSchema.emplace("type", Entry.ReturnsVoid ? "null" : TypeName(Entry.ResultType));
        Root.emplace("resultSchema", FJsonValue(std::move(ResultSchema)));
        return FJsonValue(std::move(Root));
    }

    std::expected<FJsonValue, CommandError> CommandRegistry::InvokeJson(std::string_view Category, std::string_view Name,
                                                                        const CommandContext& Context,
                                                                        const FJsonValue::Object& Input) const
    {
        const Command* Entry = Find(Category, Name);
        if (Entry == nullptr)
            return std::unexpected(CommandError{{}, "Unknown command"});
        if (Entry->InvokeJson != nullptr)
            return Entry->InvokeJson(Context, Types, Input);
        for (const auto& [Key, Unused] : Input)
        {
            (void)Unused;
            if (std::ranges::find(Entry->Parameters, Key, &Parameter::Name) == Entry->Parameters.end())
                return std::unexpected(CommandError{Key, "Unknown option", CommandErrorKind::UnknownOption});
        }
        std::vector<std::string> Values(Entry->Parameters.size());
        for (size_t Index = 0; Index < Entry->Parameters.size(); ++Index)
        {
            const auto& Param = Entry->Parameters[Index];
            const auto It = Input.find(Param.Name);
            if (It == Input.end())
            {
                if (Param.Required)
                    return std::unexpected(CommandError{Param.Name, "Missing required option",
                                                         CommandErrorKind::MissingParameter});
                Values[Index] = Param.Default;
            }
            else
            {
                Values[Index] = CliText(It->second, Param.Type);
            }
        }
        Detail::CliTypeRegistryScope Scope(Types);
        auto Invoked = Entry->Invoke(Context, Values);
        if (!Invoked)
            return std::unexpected(std::move(Invoked.error()));
        return ResultValue(*Invoked, Entry->ResultType, Entry->ReturnsVoid);
    }

    int CommandRegistry::Run(std::span<const std::string_view> Args, const CommandContext& Context) const
    {
        return Run(Args, Context, std::cout, std::cerr, std::cin);
    }

    int CommandRegistry::Run(std::span<const std::string_view> Args, const CommandContext& Context,
                             std::ostream& Out, std::ostream& Err) const
    {
        return Run(Args, Context, Out, Err, std::cin);
    }

    int CommandRegistry::Run(std::span<const std::string_view> Args, const CommandContext& Context,
                             std::ostream& Out, std::ostream& Err, std::istream& In) const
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
                FJsonValue::Object Error;
                Error.emplace("code", std::string(Code));
                Error.emplace("message", std::string(Message));
                if (!Parameter.empty())
                    Error.emplace("parameter", std::string(Parameter));
                FJsonValue::Object Envelope;
                Envelope.emplace("error", FJsonValue(std::move(Error)));
                Envelope.emplace("ok", false);
                Envelope.emplace("schemaVersion", std::int64_t{1});
                Out << FJsonValue(std::move(Envelope)).Serialize() << '\n';
            }
            else
                Err << Message << " " << Parameter << '\n';
            return Exit;
        };
        auto FailCommand = [&](const CommandError& Error) {
            if (Error.Kind == CommandErrorKind::MissingParameter)
                return Fail(2, "MISSING_PARAMETER", Error.Message, Error.Flag);
            if (Error.Kind == CommandErrorKind::UnknownOption)
                return Fail(2, "UNKNOWN_OPTION", Error.Message, Error.Flag);
            if (Error.Kind == CommandErrorKind::InvalidValue)
                return Fail(4, "INVALID_VALUE", Error.Message, Error.Flag);
            if (Error.Kind == CommandErrorKind::ObjectNotFound)
                return Fail(4, "OBJECT_NOT_FOUND", Error.Message, Error.Flag);
            // 兼容旧宿主：未设置 Kind 但带选项名的错误沿用对象解析失败语义。
            if (Error.Kind == CommandErrorKind::Business && !Error.Flag.empty())
                return Fail(4, "OBJECT_NOT_FOUND", Error.Message, Error.Flag);
            return Fail(5, "COMMAND_FAILED", Error.Message);
        };
        auto Success = [&](const FJsonValue& Result) {
            if (Json)
            {
                FJsonValue::Object Envelope;
                Envelope.emplace("ok", true);
                Envelope.emplace("result", Result);
                Envelope.emplace("schemaVersion", std::int64_t{1});
                Out << FJsonValue(std::move(Envelope)).Serialize() << '\n';
            }
            return 0;
        };
        if (Args.size() < 2)
            return Fail(2, "INVALID_USAGE", "Expected commands list, commands help or <category> <name>");

        if (Args[0] == "commands" && Args[1] == "list")
        {
            if (Args.size() != 2 && !(Args.size() == 4 && Args[2] == "--category"))
                return Fail(2, "INVALID_USAGE", "Expected commands list [--category NAME]");
            std::string_view Category = Args.size() == 4 ? Args[3] : std::string_view{};
            if (Json)
                return Success(ListJson(Category));
            std::string Output;
            for (const auto& Entry : All())
            {
                if (!Category.empty() && Entry->Category != Category)
                    continue;
                auto Summary = Entry->Description.substr(0, Entry->Description.find('\n'));
                if (!Output.empty())
                    Output += '\n';
                Output += Entry->Category + " " + Entry->Name + "  " + Summary;
            }
            Out << Output << '\n';
            return 0;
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
        const auto& Entry = Found->second;
        if (ShowHelp)
        {
            if (Json)
                return Success(HelpJson(Entry));
            auto Usage = Entry.Category + " " + Entry.Name;
            for (const auto& Param : Entry.Parameters)
                Usage += Param.Required ? " " + Param.Flag + " <string>" : " [" + Param.Flag + " <string>]";
            Out << Usage << '\n' << Entry.Description << '\n';
            return 0;
        }

        std::vector<std::string> Values(Entry.Parameters.size());
        std::vector<bool> Seen(Values.size());
        bool HasInput = false;
        std::string InputText;
        bool Mixed = false;
        for (size_t I = 2; I < Args.size();)
        {
            if (Args[I] == "--input-json")
            {
                if (HasInput)
                    return Fail(2, "DUPLICATE_PARAMETER", "Duplicate parameter", Args[I]);
                if (I + 1 == Args.size())
                    return Fail(2, "MISSING_PARAMETER", "Missing value", Args[I]);
                HasInput = true;
                InputText = std::string(Args[I + 1]);
                I += 2;
                continue;
            }
            Mixed = true;
            auto It = std::ranges::find(Entry.Parameters, Args[I], &Parameter::Flag);
            if (It == Entry.Parameters.end())
                return Fail(2, "UNKNOWN_OPTION", "Unknown option", Args[I]);
            auto Index = static_cast<size_t>(It - Entry.Parameters.begin());
            if (Seen[Index])
                return Fail(2, "DUPLICATE_PARAMETER", "Duplicate parameter", Args[I]);
            if (I + 1 == Args.size())
                return Fail(2, "MISSING_PARAMETER", "Missing value", Args[I]);
            Seen[Index] = true;
            Values[Index] = std::string(Args[I + 1]);
            I += 2;
        }
        if (HasInput && Mixed)
            return Fail(2, "INVALID_USAGE", "Do not combine --input-json with other options");

        Detail::CliTypeRegistryScope RegistryScope(Types);
        InvocationResult Invoked;
        FJsonValue JsonResult;
        bool bJsonResult = false;
        if (HasInput)
        {
            if (InputText == "-")
                InputText.assign(std::istreambuf_iterator<char>(In), std::istreambuf_iterator<char>());
            auto Parsed = FJsonValue::Parse(InputText);
            if (!Parsed)
                return Fail(4, "INVALID_VALUE", Parsed.error(), "--input-json");
            if (!Parsed->IsObject())
                return Fail(4, "INVALID_VALUE", "Expected a JSON object", "--input-json");
            const auto& Object = Parsed->AsObject();
            for (const auto& [Key, Unused] : Object)
            {
                (void)Unused;
                if (std::ranges::find(Entry.Parameters, Key, &Parameter::Name) == Entry.Parameters.end())
                    return Fail(2, "UNKNOWN_OPTION", "Unknown option", Key);
            }
            for (size_t Index = 0; Index < Entry.Parameters.size(); ++Index)
            {
                if (Object.contains(Entry.Parameters[Index].Name))
                    continue;
                if (Entry.Parameters[Index].Required)
                    return Fail(2, "MISSING_PARAMETER", "Missing required option", Entry.Parameters[Index].Name);
            }
            if (Entry.InvokeJson != nullptr)
            {
                auto Result = Entry.InvokeJson(Context, Types, Object);
                if (!Result)
                    Invoked = std::unexpected(std::move(Result.error()));
                else
                {
                    JsonResult = std::move(*Result);
                    bJsonResult = true;
                }
            }
            else
            {
                for (size_t Index = 0; Index < Entry.Parameters.size(); ++Index)
                {
                    auto It = Object.find(Entry.Parameters[Index].Name);
                    if (It == Object.end())
                        Values[Index] = Entry.Parameters[Index].Default;
                    else
                        Values[Index] = CliText(It->second, Entry.Parameters[Index].Type);
                }
                Invoked = Entry.Invoke(Context, Values);
            }
        }
        else
        {
            for (size_t Index = 0; Index < Seen.size(); ++Index)
            {
                if (Seen[Index])
                    continue;
                if (Entry.Parameters[Index].Required)
                    return Fail(2, "MISSING_PARAMETER", "Missing required option", Entry.Parameters[Index].Flag);
                Values[Index] = Entry.Parameters[Index].Default;
            }
            Invoked = Entry.Invoke(Context, Values);
        }

        if (!Invoked)
            return FailCommand(Invoked.error());
        if (bJsonResult)
        {
            if (Json)
                return Success(JsonResult);
            Out << TextOf(JsonResult, Entry) << '\n';
            return 0;
        }
        if (Json)
        {
            auto Converted = ResultValue(*Invoked, Entry.ResultType, Entry.ReturnsVoid);
            if (!Converted)
                return FailCommand(Converted.error());
            return Success(*Converted);
        }
        Out << *Invoked << '\n';
        return 0;
    }
}
