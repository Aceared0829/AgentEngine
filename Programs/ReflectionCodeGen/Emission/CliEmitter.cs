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
                    Output.AppendLine($"            {{{CppFormat.Literal(Flags[Index])}, {CppFormat.Literal(Entry.Parameters[Index])}, {FormatValue}, {CppFormat.ValueType(Parameter.Kind)}, {CppFormat.StringList(Parameter.EnumValues)}, {(Parameter.DefaultValue == null ? "true" : "false")}, {CppFormat.Literal(Parameter.DefaultValue ?? "")}}},");
                }
                Output.AppendLine($"        }}, {(Entry.bReturnsVoid ? "true" : "false")},");
                bool bUsesContext = Entry.ParameterInfo.Any(Parameter => Parameter.ObjectType != null);
                Output.AppendLine(bUsesContext
                    ? "        [](const AgentEngine::CommandContext& Context, std::span<const std::string> Args) -> AgentEngine::InvocationResult {"
                    : "        [](const AgentEngine::CommandContext&, std::span<const std::string> Args) -> AgentEngine::InvocationResult {");
                // 在进入用户函数前完成所有对象解析，失败时携带具体参数名返回。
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
                // CLI 名字选择的是特定声明，即使同名函数可以接受相同的外部输入也要精确取址。
                string ReturnType = Entry.ReturnType;
                string Signature = $"{ReturnType} (*)({string.Join(", ", Entry.NativeParameters)})";
                string Target = Entry.HelperName == null ? Entry.Function :
                    $"AgentEngine::Detail::TypeAccess<::{Entry.OwnerType}>::{Entry.HelperName}";
                string Call = $"static_cast<{Signature}>(&::{Target})({string.Join(", ", Arguments)})";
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
                Output.AppendLine("        }, " + CppFormat.ValueType(Entry.ResultInfo.Kind) + ", " +
                                  CppFormat.StringList(Entry.ResultInfo.EnumValues) + "});");
            }
            Output.AppendLine("    return Registry.Add(Entries);\n}");
            return Output.ToString();
        }
    }
}
