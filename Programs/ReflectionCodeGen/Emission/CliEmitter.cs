using System.Text;

namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>生成 CLI 命令表与 TypeAccess 内的私有成员辅助函数；不拥有命令校验规则。</summary>
    internal static class CliEmitter
    {
        public static string EmitHelper(FCommand Command)
        {
            var Output = new StringBuilder();
            var Names = Command.NativeParameters.Select((_, Index) => $"Arg{Index}").ToArray();
            string Parameters = string.Join(", ", Command.NativeParameters.Select((Type, Index) => $"{Type} {Names[Index]}"));
            Output.AppendLine($"    static {Command.ReturnType} {Command.HelperName}({Parameters})");
            Output.AppendLine("    {");
            string Invocation = Command.bInstance
                ? $"(Arg0->*static_cast<{Command.PointerType}>(&::{Command.Function}))({string.Join(", ", Names.Skip(1))})"
                : $"static_cast<{Command.PointerType}>(&::{Command.Function})({string.Join(", ", Names)})";
            Output.AppendLine($"        return {Invocation};");
            Output.AppendLine("    }");
            return Output.ToString();
        }

        public static string EmitRegistration(string Module, IReadOnlyList<FCommand> Commands)
        {
            var Output = new StringBuilder();
            Output.AppendLine($"AgentEngine::RegistrationResult Register{Module}CLI(AgentEngine::CommandRegistry& Registry)\n{{");
            Output.AppendLine("    std::vector<AgentEngine::Command> Entries;");
            foreach (var Entry in Commands.OrderBy(Candidate => Candidate.Category, StringComparer.Ordinal)
                                            .ThenBy(Candidate => Candidate.Name, StringComparer.Ordinal))
            {
                var Flags = Entry.Parameters.Select(CppFormat.Flag).ToArray();
                Output.AppendLine($"    Entries.push_back({{{CppFormat.Literal(Entry.Category)}, {CppFormat.Literal(Entry.Name)},");
                Output.AppendLine($"        {CppFormat.Literal(Entry.Description)}, {CppFormat.Literal(Entry.Function)}, {CppFormat.Literal(Entry.Origin)}, {{");
                for (int Index = 0; Index < Flags.Length; Index++)
                {
                    var Parameter = Entry.ParameterInfo[Index];
                    // Format 是字段值而不是初始化列表，因此对象格式在此单独展开。
                    string FormatValue = Parameter.ObjectType is string ObjectType ? $"::AgentEngine::ObjectResolver<{ObjectType}>::Format" : "\"\"";
                    Output.AppendLine($"            {{{CppFormat.Literal(Flags[Index])}, {CppFormat.Literal(Entry.Parameters[Index])}, {FormatValue}, {CppFormat.ValueType(Parameter.Kind)}, {CppFormat.StringList(Parameter.EnumValues)}, {(Parameter.DefaultValue == null ? "true" : "false")}, {CppFormat.Literal(Parameter.DefaultValue ?? "")}, {CppFormat.Literal(Parameter.Description)}}},");
                }
                Output.AppendLine($"        }}, {(Entry.bReturnsVoid ? "true" : "false")},");
                Output.Append(EmitInvoke(Entry, Flags));
                Output.AppendLine("        }, " + CppFormat.ValueType(Entry.ResultInfo.Kind) + ", " +
                                  CppFormat.StringList(Entry.ResultInfo.EnumValues) + ", // Invoke");
                Output.Append(EmitInvokeJson(Entry, Flags));
                Output.Append(EmitInputSchema(Entry));
                Output.Append(EmitResultSchema(Entry));
                Output.AppendLine("    });");
            }
            Output.AppendLine("    return Registry.Add(Entries);\n}");
            return Output.ToString();
        }

        private static bool InputNeedsRegistry(FCommand Entry) =>
            Entry.ParameterInfo.Any(Parameter => Parameter.Kind == FValueKind.Structured);

        private static bool ResultNeedsRegistry(FCommand Entry) =>
            Entry.ResultInfo.Kind == FValueKind.Structured;

        private static bool NeedsTypeRegistry(FCommand Entry) =>
            InputNeedsRegistry(Entry) || ResultNeedsRegistry(Entry);

        private static string EmitInvoke(FCommand Entry, string[] Flags)
        {
            var Output = new StringBuilder();
            bool bUsesContext = Entry.ParameterInfo.Any(Parameter => Parameter.ObjectType != null);
            string ArgsParameter = Flags.Length == 0
                ? "std::span<const std::string>"
                : "std::span<const std::string> Args";
            Output.AppendLine(bUsesContext
                ? $"        [](const AgentEngine::CommandContext& Context, {ArgsParameter}) -> AgentEngine::InvocationResult {{"
                : $"        [](const AgentEngine::CommandContext&, {ArgsParameter}) -> AgentEngine::InvocationResult {{");
            if (NeedsTypeRegistry(Entry))
            {
                Output.AppendLine("            if (::AgentEngine::Detail::CliTypeRegistry() == nullptr)");
                Output.AppendLine("                return std::unexpected(AgentEngine::CommandError{std::string{}, \"Type registry is not set\", AgentEngine::CommandErrorKind::InvalidValue});");
            }
            var Arguments = new List<string>();
            for (int Index = 0; Index < Flags.Length; Index++)
            {
                var Parameter = Entry.ParameterInfo[Index];
                if (Parameter.ObjectType is string NativeType)
                {
                    Output.AppendLine($"            auto* Object{Index} = ::AgentEngine::ObjectResolver<{NativeType}>::Resolve(Context, Args[{Index}]);");
                    Output.AppendLine($"            if (!Object{Index}) return std::unexpected(AgentEngine::CommandError{{{CppFormat.Literal(Flags[Index])}, \"Unknown object identifier\", AgentEngine::CommandErrorKind::ObjectNotFound}});");
                    Arguments.Add($"Object{Index}");
                }
                else if (Parameter.Kind == FValueKind.String)
                {
                    Arguments.Add($"Args[{Index}]");
                }
                else if (Parameter.Kind == FValueKind.Structured)
                {
                    string Type = CppFormat.DeclarableType(Parameter.NativeType);
                    Output.AppendLine($"            auto Parsed{Index} = AgentEngine::FJsonValue::Parse(Args[{Index}]);");
                    Output.AppendLine($"            if (!Parsed{Index}) return std::unexpected(AgentEngine::Detail::InvalidValue({CppFormat.Literal(Flags[Index])}, Parsed{Index}.error()));");
                    Output.AppendLine($"            auto Value{Index} = AgentEngine::FromJson<{Type}>(*::AgentEngine::Detail::CliTypeRegistry(), *Parsed{Index});");
                    Output.AppendLine($"            if (!Value{Index}) return std::unexpected(AgentEngine::Detail::InvalidValue({CppFormat.Literal(Flags[Index])}, Value{Index}.error().Message));");
                    Arguments.Add($"*Value{Index}");
                }
                else
                {
                    string Parser = Parameter.Kind switch
                    {
                        FValueKind.Boolean => $"AgentEngine::Detail::ParseBoolean(Args[{Index}], {CppFormat.Literal(Flags[Index])})",
                        FValueKind.Integer => $"AgentEngine::Detail::ParseInteger<{CppFormat.ValueTypeName(Parameter.NativeType)}>(Args[{Index}], {CppFormat.Literal(Flags[Index])})",
                        FValueKind.Number => $"AgentEngine::Detail::ParseNumber<{CppFormat.ValueTypeName(Parameter.NativeType)}>(Args[{Index}], {CppFormat.Literal(Flags[Index])})",
                        FValueKind.Enum => $"AgentEngine::Detail::ParseEnum(Args[{Index}], {CppFormat.Literal(Flags[Index])}, {CppFormat.EnumValues(Parameter.NativeType, Parameter.EnumValues)})",
                        _ => throw new InvalidOperationException("Unsupported CLI parameter")
                    };
                    Output.AppendLine($"            auto Value{Index} = {Parser};");
                    Output.AppendLine($"            if (!Value{Index}) return std::unexpected(Value{Index}.error());");
                    Arguments.Add($"*Value{Index}");
                }
            }
            string ReturnType = Entry.ReturnType;
            string Signature = $"{ReturnType} (*)({string.Join(", ", Entry.NativeParameters)})";
            string Target = Entry.HelperName == null ? Entry.Function :
                $"AgentEngine::Detail::TypeAccess<::{Entry.OwnerType}>::{Entry.HelperName}";
            string Call = $"static_cast<{Signature}>(&::{Target})({string.Join(", ", Arguments)})";
            if (Entry.ResultInfo.Kind == FValueKind.Structured)
            {
                if (ReturnType.StartsWith("std::expected", StringComparison.Ordinal))
                {
                    Output.AppendLine($"            auto Native = {Call};");
                    Output.AppendLine("            if (!Native) return std::unexpected(AgentEngine::CommandError{{}, std::move(Native.error())});");
                    if (Entry.bReturnsVoid)
                        Output.AppendLine("            return {};");
                    else
                        EmitSerializedReturn(Output, "*Native");
                }
                else if (Entry.bReturnsVoid)
                {
                    Output.AppendLine($"            {Call};");
                    Output.AppendLine("            return {};");
                }
                else
                {
                    EmitSerializedReturn(Output, Call);
                }
            }
            else
            {
                string Formatter = CppFormat.ResultFormatter(Entry.ResultInfo);
                if (ReturnType.StartsWith("std::expected", StringComparison.Ordinal))
                {
                    Output.AppendLine(Formatter.Length == 0
                        ? $"            return AgentEngine::AdaptResult({Call});"
                        : $"            return AgentEngine::AdaptResult({Call}{Formatter});");
                }
                else if (Entry.bReturnsVoid)
                {
                    Output.AppendLine($"            {Call};\n            return {{}};");
                }
                else if (Formatter.Length == 0)
                {
                    Output.AppendLine($"            return {Call};");
                }
                else
                {
                    Output.AppendLine($"            return {Formatter[2..]}({Call});");
                }
            }
            return Output.ToString();
        }

        private static void EmitSerializedReturn(StringBuilder Output, string Expression)
        {
            Output.AppendLine($"            auto Encoded = AgentEngine::ToJson(*::AgentEngine::Detail::CliTypeRegistry(), {Expression});");
            Output.AppendLine("            if (!Encoded) return std::unexpected(AgentEngine::CommandError{{}, Encoded.error().Message, AgentEngine::CommandErrorKind::Business});");
            Output.AppendLine("            return Encoded->Serialize();");
        }

        private static string EmitInvokeJson(FCommand Entry, string[] Flags)
        {
            var Output = new StringBuilder();
            bool bUsesContext = Entry.ParameterInfo.Any(Parameter => Parameter.ObjectType != null);
            bool bNeedsRegistry = NeedsTypeRegistry(Entry);
            string Context = bUsesContext ? "const AgentEngine::CommandContext& Context" : "const AgentEngine::CommandContext&";
            string Types = bNeedsRegistry ? "const AgentEngine::TypeRegistry* Types" : "const AgentEngine::TypeRegistry*";
            Output.AppendLine($"        []({Context}, {Types}, const AgentEngine::FJsonValue::Object& Input) -> std::expected<AgentEngine::FJsonValue, AgentEngine::CommandError> {{");
            if (bNeedsRegistry)
            {
                Output.AppendLine("            if (Types == nullptr)");
                Output.AppendLine("                return std::unexpected(AgentEngine::CommandError{std::string{}, \"Type registry is not set\", AgentEngine::CommandErrorKind::InvalidValue});");
            }
            if (Flags.Length == 0)
            {
                Output.AppendLine("            for (const auto& [Key, Unused] : Input)");
                Output.AppendLine("            {");
                Output.AppendLine("                (void)Unused;");
                Output.AppendLine("                return std::unexpected(AgentEngine::CommandError{Key, \"Unknown input field\", AgentEngine::CommandErrorKind::UnknownOption});");
                Output.AppendLine("            }");
            }
            else
            {
                string Compare = string.Join(" && ", Entry.Parameters.Select(Name => $"Key != {CppFormat.Literal(Name)}"));
                Output.AppendLine("            for (const auto& [Key, Unused] : Input)");
                Output.AppendLine("            {");
                Output.AppendLine("                (void)Unused;");
                Output.AppendLine($"                if ({Compare})");
                Output.AppendLine("                    return std::unexpected(AgentEngine::CommandError{Key, \"Unknown input field\", AgentEngine::CommandErrorKind::UnknownOption});");
                Output.AppendLine("            }");
            }
            var Arguments = new List<string>();
            for (int Index = 0; Index < Flags.Length; Index++)
            {
                var Parameter = Entry.ParameterInfo[Index];
                string Flag = CppFormat.Literal(Flags[Index]);
                string Name = CppFormat.Literal(Entry.Parameters[Index]);
                Output.AppendLine($"            auto Found{Index} = Input.find({Name});");
                Output.AppendLine($"            const bool bFound{Index} = Found{Index} != Input.end();");
                if (Parameter.ObjectType is string NativeType)
                {
                    Output.AppendLine($"            std::string Id{Index};");
                    Output.AppendLine($"            if (bFound{Index})");
                    Output.AppendLine("            {");
                    Output.AppendLine($"                if (!Found{Index}->second.IsString()) return std::unexpected(AgentEngine::Detail::InvalidValue({Flag}, \"Invalid object identifier\"));");
                    Output.AppendLine($"                Id{Index} = Found{Index}->second.AsString();");
                    Output.AppendLine("            }");
                    EmitMissing(Output, Parameter, Index, Flag, $"Id{Index} = {CppFormat.Literal(Parameter.DefaultValue ?? "")};", Name, "MissingParameter");
                    Output.AppendLine($"            auto* Object{Index} = ::AgentEngine::ObjectResolver<{NativeType}>::Resolve(Context, Id{Index});");
                    Output.AppendLine($"            if (!Object{Index}) return std::unexpected(AgentEngine::CommandError{{{Flag}, \"Unknown object identifier\", AgentEngine::CommandErrorKind::ObjectNotFound}});");
                    Arguments.Add($"Object{Index}");
                }
                else if (Parameter.Kind == FValueKind.Structured)
                {
                    string Type = CppFormat.DeclarableType(Parameter.NativeType);
                    if (Parameter.DefaultValue != null)
                        Output.AppendLine($"            AgentEngine::FJsonValue Owned{Index};");
                    Output.AppendLine($"            const AgentEngine::FJsonValue* Slot{Index} = nullptr;");
                    Output.AppendLine($"            if (bFound{Index}) Slot{Index} = &Found{Index}->second;");
                    if (Parameter.DefaultValue != null)
                    {
                        Output.AppendLine($"            else");
                        Output.AppendLine("            {");
                        Output.AppendLine($"                auto ParsedDefault{Index} = AgentEngine::FJsonValue::Parse({CppFormat.Literal(Parameter.DefaultValue)});");
                        Output.AppendLine($"                if (!ParsedDefault{Index}) return std::unexpected(AgentEngine::Detail::InvalidValue({Flag}, ParsedDefault{Index}.error()));");
                        Output.AppendLine($"                Owned{Index} = std::move(*ParsedDefault{Index});");
                        Output.AppendLine($"                Slot{Index} = &Owned{Index};");
                        Output.AppendLine("            }");
                    }
                    else
                    {
                        Output.AppendLine($"            else return std::unexpected(AgentEngine::CommandError{{{Name}, \"Missing required option\", AgentEngine::CommandErrorKind::MissingParameter}});");
                    }
                    Output.AppendLine($"            auto Value{Index} = AgentEngine::FromJson<{Type}>(*Types, *Slot{Index});");
                    Output.AppendLine($"            if (!Value{Index}) return std::unexpected(AgentEngine::Detail::InvalidValue({Flag}, Value{Index}.error().Message));");
                    Arguments.Add($"*Value{Index}");
                }
                else if (Parameter.Kind == FValueKind.String)
                {
                    Output.AppendLine($"            std::string Text{Index};");
                    Output.AppendLine($"            if (bFound{Index})");
                    Output.AppendLine("            {");
                    Output.AppendLine($"                if (!Found{Index}->second.IsString()) return std::unexpected(AgentEngine::Detail::InvalidValue({Flag}, \"Expected string value\"));");
                    Output.AppendLine($"                Text{Index} = Found{Index}->second.AsString();");
                    Output.AppendLine("            }");
                    EmitMissing(Output, Parameter, Index, Flag, $"Text{Index} = {CppFormat.Literal(Parameter.DefaultValue ?? "")};", Name, "MissingParameter");
                    Arguments.Add($"Text{Index}");
                }
                else
                {
                    string Parser = ScalarParser(Parameter, $"Text{Index}", Flag);
                    Output.AppendLine($"            std::string Text{Index};");
                    Output.AppendLine($"            if (bFound{Index})");
                    Output.AppendLine("            {");
                    switch (Parameter.Kind)
                    {
                        case FValueKind.Boolean:
                            Output.AppendLine($"                if (!Found{Index}->second.IsBoolean()) return std::unexpected(AgentEngine::Detail::InvalidValue({Flag}, \"Expected boolean value\"));");
                            Output.AppendLine($"                Text{Index} = Found{Index}->second.AsBoolean() ? \"true\" : \"false\";");
                            break;
                        case FValueKind.Integer:
                            Output.AppendLine($"                if (!Found{Index}->second.IsInteger()) return std::unexpected(AgentEngine::Detail::InvalidValue({Flag}, \"Expected integer value\"));");
                            Output.AppendLine($"                Text{Index} = AgentEngine::Detail::JsonIntegerText(Found{Index}->second);");
                            break;
                        case FValueKind.Number:
                            Output.AppendLine($"                if (!Found{Index}->second.IsInteger() && !Found{Index}->second.IsNumber()) return std::unexpected(AgentEngine::Detail::InvalidValue({Flag}, \"Expected number value\"));");
                            Output.AppendLine($"                if (Found{Index}->second.IsNumber() && !std::isfinite(Found{Index}->second.AsNumber())) return std::unexpected(AgentEngine::Detail::InvalidValue({Flag}, \"Expected finite number value\"));");
                            Output.AppendLine($"                Text{Index} = Found{Index}->second.IsInteger() ? AgentEngine::Detail::JsonIntegerText(Found{Index}->second) : AgentEngine::Detail::FormatNumber(Found{Index}->second.AsNumber());");
                            break;
                        default:
                            Output.AppendLine($"                if (!Found{Index}->second.IsString()) return std::unexpected(AgentEngine::Detail::InvalidValue({Flag}, \"Expected string value\"));");
                            Output.AppendLine($"                Text{Index} = Found{Index}->second.AsString();");
                            break;
                    }
                    Output.AppendLine("            }");
                    EmitMissing(Output, Parameter, Index, Flag, $"Text{Index} = {CppFormat.Literal(Parameter.DefaultValue ?? "")};", Name, "MissingParameter");
                    Output.AppendLine($"            auto Value{Index} = {Parser};");
                    Output.AppendLine($"            if (!Value{Index}) return std::unexpected(Value{Index}.error());");
                    Arguments.Add($"*Value{Index}");
                }
            }
            string ReturnType = Entry.ReturnType;
            string Signature = $"{ReturnType} (*)({string.Join(", ", Entry.NativeParameters)})";
            string Target = Entry.HelperName == null ? Entry.Function :
                $"AgentEngine::Detail::TypeAccess<::{Entry.OwnerType}>::{Entry.HelperName}";
            string Call = $"static_cast<{Signature}>(&::{Target})({string.Join(", ", Arguments)})";
            if (ReturnType.StartsWith("std::expected", StringComparison.Ordinal))
            {
                Output.AppendLine($"            auto Native = {Call};");
                Output.AppendLine("            if (!Native) return std::unexpected(AgentEngine::CommandError{{}, std::move(Native.error())});");
                if (Entry.bReturnsVoid)
                    Output.AppendLine("            return AgentEngine::FJsonValue(nullptr);");
                else
                    EmitJsonResult(Output, Entry, "*Native");
            }
            else if (Entry.bReturnsVoid)
            {
                Output.AppendLine($"            {Call};");
                Output.AppendLine("            return AgentEngine::FJsonValue(nullptr);");
            }
            else
            {
                EmitJsonResult(Output, Entry, Call);
            }
            Output.AppendLine("        }, // InvokeJson");
            return Output.ToString();
        }

        private static void EmitMissing(StringBuilder Output, FParameter Parameter, int Index, string Flag,
            string AssignDefault, string? ErrorName = null, string ErrorKind = "InvalidValue")
        {
            Output.AppendLine($"            if (!bFound{Index})");
            Output.AppendLine("            {");
            if (Parameter.DefaultValue == null)
                Output.AppendLine($"                return std::unexpected(AgentEngine::CommandError{{{ErrorName ?? Flag}, \"Missing required option\", AgentEngine::CommandErrorKind::{ErrorKind}}});");
            else
                Output.AppendLine($"                {AssignDefault}");
            Output.AppendLine("            }");
        }

        private static string ScalarParser(FParameter Parameter, string Text, string Flag) => Parameter.Kind switch
        {
            FValueKind.Boolean => $"AgentEngine::Detail::ParseBoolean({Text}, {Flag})",
            FValueKind.Integer => $"AgentEngine::Detail::ParseInteger<{CppFormat.ValueTypeName(Parameter.NativeType)}>({Text}, {Flag})",
            FValueKind.Number => $"AgentEngine::Detail::ParseNumber<{CppFormat.ValueTypeName(Parameter.NativeType)}>({Text}, {Flag})",
            FValueKind.Enum => $"AgentEngine::Detail::ParseEnum({Text}, {Flag}, {CppFormat.EnumValues(Parameter.NativeType, Parameter.EnumValues)})",
            _ => throw new InvalidOperationException("Unsupported CLI parameter"),
        };

        private static void EmitJsonResult(StringBuilder Output, FCommand Entry, string Expression)
        {
            var Result = Entry.ResultInfo;
            if (Result.Kind == FValueKind.Structured)
            {
                Output.AppendLine($"            auto Encoded = AgentEngine::ToJson(*Types, {Expression});");
                Output.AppendLine("            if (!Encoded) return std::unexpected(AgentEngine::CommandError{{}, Encoded.error().Message, AgentEngine::CommandErrorKind::Business});");
                Output.AppendLine("            return std::move(*Encoded);");
                return;
            }
            if (Result.Kind == FValueKind.Boolean)
            {
                Output.AppendLine($"            return AgentEngine::FJsonValue(static_cast<bool>({Expression}));");
                return;
            }
            if (Result.Kind is FValueKind.Integer or FValueKind.Number)
            {
                string Function = Result.Kind == FValueKind.Integer ? "FormatInteger" : "FormatNumber";
                Output.AppendLine($"            auto Text = AgentEngine::Detail::{Function}({Expression});");
                Output.AppendLine("            if (Text == \"null\") return std::unexpected(AgentEngine::CommandError{{}, \"Result cannot be represented as JSON\", AgentEngine::CommandErrorKind::Business});");
                Output.AppendLine("            auto Parsed = AgentEngine::FJsonValue::Parse(Text);");
                Output.AppendLine("            if (!Parsed) return std::unexpected(AgentEngine::CommandError{{}, Parsed.error(), AgentEngine::CommandErrorKind::InvalidValue});");
                Output.AppendLine("            return std::move(*Parsed);");
                return;
            }
            if (Result.Kind == FValueKind.Enum)
            {
                Output.AppendLine($"            auto Value = {Expression};");
                string Type = "::" + CppFormat.ValueTypeName(Result.NativeType);
                foreach (string Name in Result.EnumValues)
                    Output.AppendLine($"            if (Value == {Type}::{Name}) return AgentEngine::FJsonValue({CppFormat.Literal(Name)});");
                Output.AppendLine("            return AgentEngine::FJsonValue(std::string(\"null\"));");
                return;
            }
            Output.AppendLine($"            return AgentEngine::FJsonValue({Expression});");
        }

        private static string EmitInputSchema(FCommand Entry)
        {
            var Output = new StringBuilder();
            bool bNeedsRegistry = InputNeedsRegistry(Entry);
            string Types = bNeedsRegistry ? "const AgentEngine::TypeRegistry* Types" : "const AgentEngine::TypeRegistry*";
            Output.AppendLine($"        []({Types}) -> std::expected<AgentEngine::FJsonValue, AgentEngine::CommandError> {{");
            if (bNeedsRegistry)
            {
                Output.AppendLine("            if (Types == nullptr)");
                Output.AppendLine("                return std::unexpected(AgentEngine::CommandError{std::string{}, \"Type registry is not set\", AgentEngine::CommandErrorKind::InvalidValue});");
            }
            Output.AppendLine("            AgentEngine::FJsonValue::Object Properties;");
            Output.AppendLine("            AgentEngine::FJsonValue::Array Required;");
            Output.AppendLine("            AgentEngine::FJsonValue::Object Definitions;");
            for (int Index = 0; Index < Entry.ParameterInfo.Length; Index++)
            {
                var Parameter = Entry.ParameterInfo[Index];
                AppendFieldSchema(Output, Parameter, $"Field{Index}");
                Output.AppendLine($"            if (Field{Index}.IsObject())");
                Output.AppendLine("            {");
                Output.AppendLine($"                auto& FieldObject{Index} = Field{Index}.AsObject();");
                Output.AppendLine($"                if (auto Defs = FieldObject{Index}.find(\"$defs\"); Defs != FieldObject{Index}.end() && Defs->second.IsObject())");
                Output.AppendLine("                {");
                Output.AppendLine("                    for (auto& [DefName, DefValue] : Defs->second.AsObject())");
                Output.AppendLine("                        Definitions.emplace(DefName, std::move(DefValue));");
                Output.AppendLine($"                    FieldObject{Index}.erase(Defs);");
                Output.AppendLine("                }");
                Output.AppendLine("            }");
                if (!string.IsNullOrEmpty(Parameter.Description))
                {
                    Output.AppendLine($"            if (Field{Index}.IsObject())");
                    Output.AppendLine($"                Field{Index}.AsObject().emplace(\"description\", AgentEngine::FJsonValue({CppFormat.Literal(Parameter.Description)}));");
                }
                Output.AppendLine($"            Properties.emplace({CppFormat.Literal(Entry.Parameters[Index])}, std::move(Field{Index}));");
                if (Parameter.DefaultValue == null)
                    Output.AppendLine($"            Required.emplace_back(AgentEngine::FJsonValue({CppFormat.Literal(Entry.Parameters[Index])}));");
            }
            Output.AppendLine("            AgentEngine::FJsonValue::Object Root;");
            Output.AppendLine("            Root.emplace(\"additionalProperties\", AgentEngine::FJsonValue(false));");
            Output.AppendLine("            Root.emplace(\"properties\", AgentEngine::FJsonValue(std::move(Properties)));");
            Output.AppendLine("            Root.emplace(\"required\", AgentEngine::FJsonValue(std::move(Required)));");
            Output.AppendLine("            Root.emplace(\"type\", AgentEngine::FJsonValue(\"object\"));");
            Output.AppendLine("            if (!Definitions.empty())");
            Output.AppendLine("                Root.emplace(\"$defs\", AgentEngine::FJsonValue(std::move(Definitions)));");
            Output.AppendLine("            return AgentEngine::FJsonValue(std::move(Root));");
            Output.AppendLine("        }, // BuildInputSchema");
            return Output.ToString();
        }

        private static string EmitResultSchema(FCommand Entry)
        {
            var Output = new StringBuilder();
            bool bNeedsRegistry = ResultNeedsRegistry(Entry);
            string Types = bNeedsRegistry ? "const AgentEngine::TypeRegistry* Types" : "const AgentEngine::TypeRegistry*";
            Output.AppendLine($"        []({Types}) -> std::expected<AgentEngine::FJsonValue, AgentEngine::CommandError> {{");
            if (bNeedsRegistry)
            {
                Output.AppendLine("            if (Types == nullptr)");
                Output.AppendLine("                return std::unexpected(AgentEngine::CommandError{std::string{}, \"Type registry is not set\", AgentEngine::CommandErrorKind::InvalidValue});");
            }
            if (Entry.bReturnsVoid)
            {
                Output.AppendLine("            AgentEngine::FJsonValue::Object Schema;");
                Output.AppendLine("            Schema.emplace(\"type\", AgentEngine::FJsonValue(\"null\"));");
                Output.AppendLine("            return AgentEngine::FJsonValue(std::move(Schema));");
            }
            else
            {
                AppendResultSchema(Output, Entry.ResultInfo, "Schema");
                Output.AppendLine("            return Schema;");
            }
            Output.AppendLine("        } // BuildResultSchema");
            return Output.ToString();
        }

        private static void AppendFieldSchema(StringBuilder Output, FParameter Parameter, string Variable)
        {
            if (Parameter.Kind == FValueKind.Structured)
            {
                Output.AppendLine($"            auto Built{Variable} = {CppFormat.RegistrySchemaCall(Parameter.NativeType)};");
                Output.AppendLine($"            if (!Built{Variable}) return std::unexpected(AgentEngine::CommandError{{{{}}, Built{Variable}.error().Message, AgentEngine::CommandErrorKind::InvalidValue}});");
                Output.AppendLine($"            auto {Variable} = std::move(*Built{Variable});");
                return;
            }
            if (Parameter.Kind == FValueKind.Enum)
            {
                EmitEnumSchema(Output, Variable, Parameter.EnumValues);
                return;
            }
            if (Parameter.ObjectType != null)
            {
                Output.AppendLine($"            AgentEngine::FJsonValue::Object {Variable}Object;");
                Output.AppendLine($"            {Variable}Object.emplace(\"type\", AgentEngine::FJsonValue(\"string\"));");
                Output.AppendLine($"            if (!std::string(::AgentEngine::ObjectResolver<{Parameter.ObjectType}>::Format).empty())");
                Output.AppendLine($"                {Variable}Object.emplace(\"format\", AgentEngine::FJsonValue(::AgentEngine::ObjectResolver<{Parameter.ObjectType}>::Format));");
                Output.AppendLine($"            AgentEngine::FJsonValue {Variable}(std::move({Variable}Object));");
                return;
            }
            if (Parameter.Kind == FValueKind.Number &&
                CppFormat.ValueTypeName(Parameter.NativeType) == "long double")
            {
                Output.AppendLine($"            AgentEngine::FJsonValue::Object {Variable}Object;");
                Output.AppendLine($"            {Variable}Object.emplace(\"type\", AgentEngine::FJsonValue(\"number\"));");
                Output.AppendLine($"            AgentEngine::FJsonValue {Variable}(std::move({Variable}Object));");
                return;
            }
            if (Parameter.Kind is FValueKind.Boolean or FValueKind.Integer or FValueKind.Number or FValueKind.String)
            {
                Output.AppendLine($"            auto Built{Variable} = {CppFormat.SchemaCall(Parameter.NativeType)};");
                Output.AppendLine($"            if (!Built{Variable}) return std::unexpected(AgentEngine::CommandError{{{{}}, Built{Variable}.error().Message, AgentEngine::CommandErrorKind::InvalidValue}});");
                Output.AppendLine($"            auto {Variable} = std::move(*Built{Variable});");
                return;
            }
            Output.AppendLine($"            AgentEngine::FJsonValue::Object {Variable}Object;");
            Output.AppendLine($"            {Variable}Object.emplace(\"type\", AgentEngine::FJsonValue(\"string\"));");
            Output.AppendLine($"            AgentEngine::FJsonValue {Variable}(std::move({Variable}Object));");
        }

        private static void AppendResultSchema(StringBuilder Output, FResult Result, string Variable)
        {
            if (Result.Kind == FValueKind.Structured)
            {
                Output.AppendLine($"            auto Built{Variable} = {CppFormat.RegistrySchemaCall(Result.NativeType)};");
                Output.AppendLine($"            if (!Built{Variable}) return std::unexpected(AgentEngine::CommandError{{{{}}, Built{Variable}.error().Message, AgentEngine::CommandErrorKind::InvalidValue}});");
                Output.AppendLine($"            auto {Variable} = std::move(*Built{Variable});");
                return;
            }
            if (Result.Kind == FValueKind.Enum)
            {
                EmitEnumSchema(Output, Variable, Result.EnumValues);
                return;
            }
            if (Result.Kind == FValueKind.Number && CppFormat.ValueTypeName(Result.NativeType) == "long double")
            {
                Output.AppendLine($"            AgentEngine::FJsonValue::Object {Variable}Object;");
                Output.AppendLine($"            {Variable}Object.emplace(\"type\", AgentEngine::FJsonValue(\"number\"));");
                Output.AppendLine($"            AgentEngine::FJsonValue {Variable}(std::move({Variable}Object));");
                return;
            }
            Output.AppendLine($"            auto Built{Variable} = {CppFormat.SchemaCall(Result.NativeType)};");
            Output.AppendLine($"            if (!Built{Variable}) return std::unexpected(AgentEngine::CommandError{{{{}}, Built{Variable}.error().Message, AgentEngine::CommandErrorKind::InvalidValue}});");
            Output.AppendLine($"            auto {Variable} = std::move(*Built{Variable});");
        }

        private static void EmitEnumSchema(StringBuilder Output, string Variable, IEnumerable<string> Names)
        {
            Output.AppendLine($"            AgentEngine::FJsonValue::Object {Variable}Object;");
            Output.AppendLine($"            {Variable}Object.emplace(\"type\", AgentEngine::FJsonValue(\"string\"));");
            Output.AppendLine($"            AgentEngine::FJsonValue::Array {Variable}Names;");
            foreach (string Name in Names)
                Output.AppendLine($"            {Variable}Names.emplace_back(AgentEngine::FJsonValue({CppFormat.Literal(Name)}));");
            Output.AppendLine($"            {Variable}Object.emplace(\"enum\", AgentEngine::FJsonValue(std::move({Variable}Names)));");
            Output.AppendLine($"            AgentEngine::FJsonValue {Variable}(std::move({Variable}Object));");
        }
    }
}
