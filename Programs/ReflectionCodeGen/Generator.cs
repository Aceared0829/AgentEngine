using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>将扫描结果转换为头文件宏和显式注册单元，输出路径由构建工具管理。</summary>
    internal static class Generator
    {
        private static string MakeLiteral(string Text) => JsonSerializer.Serialize(Text,
            new JsonSerializerOptions { Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping });

        private static string MakeFlag(string Name) =>
            "--" + Regex.Replace(Name, "([a-z0-9])([A-Z])", "$1-$2").ToLowerInvariant();

        private static string CppValueType(FValueKind Kind) => Kind switch
        {
            FValueKind.Boolean => "AgentEngine::ValueType::Boolean",
            FValueKind.Integer => "AgentEngine::ValueType::Integer",
            FValueKind.Number => "AgentEngine::ValueType::Number",
            FValueKind.Enum => "AgentEngine::ValueType::Enum",
            FValueKind.Object => "AgentEngine::ValueType::Object",
            _ => "AgentEngine::ValueType::String"
        };

        private static string ValueTypeName(string NativeType)
        {
            string Result = NativeType.Trim();
            if (Result.StartsWith("const ", StringComparison.Ordinal))
                Result = Result[6..].TrimStart();
            if (Result.EndsWith('&'))
                Result = Result[..^1].TrimEnd();
            return Result;
        }

        private static string CppStringList(IEnumerable<string> Values) =>
            "{" + string.Join(", ", Values.Select(MakeLiteral)) + "}";

        private static string CppEnumValues(string NativeType, IEnumerable<string> Values)
        {
            string Type = "::" + ValueTypeName(NativeType);
            var Items = Values.Select(Name => $"{{{MakeLiteral(Name)}, {Type}::{Name}}}");
            return $"std::array<std::pair<std::string_view, {Type}>, {Values.Count()}>{{{{{string.Join(", ", Items)}}}}}";
        }

        private static string ResultFormatter(FResult Result)
        {
            if (Result.bReturnsVoid || Result.Kind == FValueKind.String)
                return "";
            if (Result.Kind is FValueKind.Integer or FValueKind.Number)
            {
                string Function = Result.Kind == FValueKind.Integer ? "FormatInteger" : "FormatNumber";
                return $", [](auto Value) {{ return AgentEngine::Detail::{Function}(Value); }}";
            }
            if (Result.Kind == FValueKind.Boolean)
                return ", [](bool Value) { return Value ? \"true\" : \"false\"; }";
            string Type = "::" + ValueTypeName(Result.NativeType);
            var Cases = new StringBuilder();
            foreach (string Name in Result.EnumValues)
                Cases.Append($"if (Value == {Type}::{Name}) return {MakeLiteral(Name)}; ");
            return $", [](auto Value) {{ {Cases}return \"null\"; }}";
        }

        // 每个头文件独立选择文件标识，行号使同一头中的多个类型获得各自的展开内容。
        public static string GenerateBody(string Identifier, List<FReflectedType> Types)
        {
            var Result = new StringBuilder("#pragma once\n#undef AGENT_CURRENT_FILE\n");
            Result.AppendLine($"#define AGENT_CURRENT_FILE {Identifier}");
            foreach (var NativeType in Types.Where(Entry => Entry.BodyLine != 0))
            {
                string Alias = NativeType.Bases.Length == 0 ? "" : $"using Super = ::{NativeType.Bases[0]};";
                string Friend = $"friend struct ::AgentEngine::Detail::TypeAccess<::{NativeType.Name}>;";
                Result.AppendLine($"#define {Identifier}_{NativeType.BodyLine} {Friend} {Alias}".TrimEnd());
            }
            return Result.ToString();
        }

        private static string FormatPairs(IEnumerable<(string Name, string Value)> Items) =>
            "{" + string.Join(", ", Items.Select(Item => $"{{{MakeLiteral(Item.Name)}, {MakeLiteral(Item.Value)}}}")) + "}";

        internal static string TypeScriptDescribeName(string Module, int Index) => $"Describe{Module}TypeScriptType{Index}";
        internal static string TypeScriptAdoptName(string Module, int Index) => $"Adopt{Module}TypeScriptType{Index}";
        internal static string TypeScriptAdoptProxyName(string Module, int Index) => $"AdoptProxy{Module}TypeScriptType{Index}";

        // 生成单个显式注册入口，宿主通过符号引用保留静态库中的注册代码。
        public static string? Generate(string Module, List<string> Headers, List<FCommand> Commands, List<FReflectedType> Types,
            IEnumerable<string>? TypeScriptTypeNames = null)
        {
            var TypeScriptTypes = new Dictionary<string, int>(StringComparer.Ordinal);
            if (TypeScriptTypeNames != null)
            {
                // 索引必须与 TypeScriptGenerator 使用的 Data.Types 下标一致，不能按去重后的数量递增。
                int Index = 0;
                foreach (string Name in TypeScriptTypeNames)
                {
                    if (!TypeScriptTypes.TryAdd(Name, Index))
                    {
                        Console.Error.WriteLine($"AgentHeaderTool: duplicate TypeScript type '{Name}'");
                        return null;
                    }
                    ++Index;
                }
            }
            var CppSource = new StringBuilder("#include <memory>\n#include <new>\n#include <utility>\n#include <AgentEngine/Reflection/Types.h>\n#include <AgentEngine/Reflection/Annotations.h>\n");
            if (Commands.Count > 0)
            {
                CppSource.AppendLine("#include <AgentEngine/CLI/Registry.h>");
            }
            foreach (var Header in Headers)
            {
                CppSource.AppendLine($"#include \"{Header.Replace('\\', '/')}\"");
            }

            // 只有生成的特化负责取成员地址，注册和调用仍使用普通的类型描述。
            foreach (var NativeType in Types)
            {
                string Owner = "::" + NativeType.Name;
                CppSource.AppendLine($"template<> struct AgentEngine::Detail::TypeAccess<{Owner}>");
                CppSource.AppendLine("{");
                CppSource.AppendLine("    static AgentEngine::TypeInfo Describe()\n    {");
                CppSource.AppendLine($"        return {{{MakeLiteral(NativeType.Name)}, AgentEngine::TypeKind::{NativeType.Kind}, {MakeLiteral(NativeType.Bases.FirstOrDefault() ?? "")},");
                CppSource.AppendLine("        {");
                foreach (var Field in NativeType.Properties)
                {
                    string Access = Field.bReadOnly ? "true" : "false";
                    CppSource.AppendLine($"            AgentEngine::Document(AgentEngine::BindProperty<{Owner}, &{Owner}::{Field.Name}, {Access}>(" +
                        $"{MakeLiteral(Field.Name)}, {MakeLiteral(Field.Type)}), {MakeLiteral(Field.Description)}),");
                }
                CppSource.AppendLine("        }, {");
                foreach (var Method in NativeType.Methods)
                {
                    string Pointer = $"&{Owner}::{Method.Name}";
                    if (Method.PointerType != null)
                    {
                        Pointer = $"static_cast<{Method.PointerType}>({Pointer})";
                    }
                    // 缺少实参时通过原声明调用，以保留默认表达式的作用域和求值时机。
                    string Fallback = "";
                    if (Method.DefaultValues.Length > 0)
                    {
                        string Receiver = Method.bStatic ? "" : "auto& Self, ";
                        string Invocation = Method.bStatic ? $"({Pointer})" : $"(Self.*{Pointer})";
                        var Cases = new StringBuilder();
                        for (int Missing = 1; Missing <= Method.Defaults; ++Missing)
                        {
                            string Values = string.Join(", ", Method.DefaultValues.TakeLast(Missing));
                            Cases.Append($"if constexpr (sizeof...(Args) + {Missing} == {Method.Arity}) " +
                                $"return AgentEngine::Detail::CaptureResult([&]() -> decltype(auto) {{ return {Invocation}(Args..., {Values}); }}); ");
                        }
                        Fallback = $", []({Receiver}auto&&... Args) -> AgentEngine::ReflectionResult {{ " +
                            $"{Cases}" +
                            "return std::unexpected(AgentEngine::ReflectionError::ArgumentCount); }";
                    }
                    else if (Method.Defaults > 0)
                    {
                        string Receiver = Method.bStatic ? "" : "auto& Self, ";
                        string Target = Method.bStatic ? Owner + "::" : "Self.";
                        // 同名重载省略尾参后可能变得有歧义，保留传齐参数的调用能力。
                        string Expression = $"{Target}{Method.Name}(Args...)";
                        Fallback = $", []({Receiver}auto&&... Args) -> AgentEngine::ReflectionResult {{ " +
                            $"if constexpr (requires {{ {Expression}; }}) " +
                            $"return AgentEngine::Detail::CaptureResult([&]() -> decltype(auto) {{ return {Expression}; }}); " +
                            "else return std::unexpected(AgentEngine::ReflectionError::AmbiguousOverload); }";
                    }
                    CppSource.AppendLine($"            AgentEngine::Document(AgentEngine::BindMethod<{Method.Defaults}, {Pointer}>({MakeLiteral(Method.Name)}, " +
                        $"{MakeLiteral(Method.Type)}{Fallback}), {MakeLiteral(Method.Description)}),");
                }
                CppSource.AppendLine($"        }}, {FormatPairs(NativeType.Values)}, typeid({Owner}), {{");
                foreach (string Base in NativeType.Bases)
                {
                    // 转换在友元作用域中完成，也适用于受保护和私有继承。
                    CppSource.AppendLine($"            {{{MakeLiteral(Base)}, [](const AgentEngine::ObjectView& View) {{");
                    CppSource.AppendLine($"                if (auto* Object = View.Mutable<{Owner}>())");
                    CppSource.AppendLine($"                    return AgentEngine::ObjectView(static_cast<::{Base}&>(*Object));");
                    CppSource.AppendLine($"                return AgentEngine::ObjectView(static_cast<const ::{Base}&>(*View.Read<{Owner}>()));");
                    CppSource.AppendLine("            }},");
                }
                CppSource.AppendLine("        }, {");
                foreach (var Constructor in NativeType.Constructors)
                {
                    // 构造与销毁都在类型专属友元内生成，允许私有构造、析构及不可移动类型。
                    string Parameters = string.Concat(Constructor.Parameters.Select(Type => ", " + Type));
                    CppSource.AppendLine($"            AgentEngine::BindConstructor<{Constructor.Defaults}{Parameters}>(" +
                        $"{MakeLiteral(Constructor.Signature)}, []<class T = {Owner}>(auto&&... Values) -> AgentEngine::CreationResult {{");
                    // 仅在省略实参时补入选中声明的默认字面量，避免短参数列表重新选重载。
                    for (int Missing = 0; Missing <= Constructor.DefaultValues.Length; ++Missing)
                    {
                        string Arguments = "Values..." + (Missing == 0 ? "" :
                            ", " + string.Join(", ", Constructor.DefaultValues.TakeLast(Missing)));
                        string Condition = Constructor.DefaultValues.Length == 0 ? "true" :
                            $"sizeof...(Values) == {Constructor.Parameters.Count - Missing}";
                        CppSource.AppendLine($"                if constexpr ({Condition} && requires(T* Ptr) {{ new (std::nothrow) T({Arguments}); delete Ptr; }})");
                        CppSource.AppendLine("                {");
                        CppSource.AppendLine($"                    auto* Object = new (std::nothrow) T({Arguments});");
                        CppSource.AppendLine("                    if (!Object) return std::unexpected(AgentEngine::ReflectionError::AllocationFailed);");
                        CppSource.AppendLine("                    return AgentEngine::DynamicObject(Object, [](void* Ptr) { delete static_cast<T*>(Ptr); });");
                        CppSource.AppendLine("                }");
                    }
                    CppSource.AppendLine("                return std::unexpected(AgentEngine::ReflectionError::NotConstructible);");
                    CppSource.AppendLine("            }),");
                }
                CppSource.AppendLine("        }, {");
                // 按源码顺序绑定原生枚举常量，保留负数、宽整数和同值别名。
                foreach (var Item in NativeType.Values)
                {
                    CppSource.AppendLine($"            AgentEngine::BindEnumEntry({MakeLiteral(Item.Name)}, {Owner}::{Item.Name}),");
                }
                CppSource.AppendLine("        }};");
                CppSource.AppendLine("    }");
                foreach (var Command in Commands.Where(Entry => Entry.OwnerType == NativeType.Name && Entry.HelperName != null))
                {
                    var Names = Command.NativeParameters.Select((_, Index) => $"Arg{Index}").ToArray();
                    string Parameters = string.Join(", ", Command.NativeParameters.Select((Type, Index) => $"{Type} {Names[Index]}"));
                    CppSource.AppendLine($"    static {Command.ReturnType} {Command.HelperName}({Parameters})");
                    CppSource.AppendLine("    {");
                    string Invocation = Command.bInstance
                        ? $"(Arg0->*static_cast<{Command.PointerType}>(&::{Command.Function}))({string.Join(", ", Names.Skip(1))})"
                        : $"static_cast<{Command.PointerType}>(&::{Command.Function})({string.Join(", ", Names)})";
                    CppSource.AppendLine($"        return {Invocation};");
                    CppSource.AppendLine("    }");
                }
                if (NativeType.Kind == "Class" && TypeScriptTypes.ContainsKey(NativeType.Name))
                {
                    // 只有 TS 导出类需要把 unique_ptr 返回值转成独占 DynamicObject；友元可调用私有构造。
                    CppSource.AppendLine($"    static AgentEngine::DynamicObject Adopt(std::unique_ptr<{Owner}> Object)");
                    CppSource.AppendLine("    {");
                    CppSource.AppendLine($"        return AgentEngine::DynamicObject(Object.release(), [](void* Pointer) {{ delete static_cast<{Owner}*>(Pointer); }});");
                    CppSource.AppendLine("    }");
                    // 脚本代理由基类指针和具体类型删除器接管，DynamicObject 的 NativeType 仍是基类。
                    CppSource.AppendLine($"    static AgentEngine::DynamicObject AdoptProxy({Owner}* Object, void (*Destroy)(void*))");
                    CppSource.AppendLine("    {");
                    CppSource.AppendLine("        return AgentEngine::DynamicObject(Object, Destroy);");
                    CppSource.AppendLine("    }");
                }
                CppSource.AppendLine("};");
                if (TypeScriptTypes.TryGetValue(NativeType.Name, out int TSIndex))
                {
                    string Describe = TypeScriptDescribeName(Module, TSIndex);
                    CppSource.AppendLine($"AgentEngine::TypeInfo {Describe}()");
                    CppSource.AppendLine("{");
                    CppSource.AppendLine($"    return AgentEngine::Detail::TypeAccess<{Owner}>::Describe();");
                    CppSource.AppendLine("}");
                    if (NativeType.Kind == "Class")
                    {
                        string Adopt = TypeScriptAdoptName(Module, TSIndex);
                        CppSource.AppendLine($"AgentEngine::DynamicObject {Adopt}(std::unique_ptr<{Owner}> Object)");
                        CppSource.AppendLine("{");
                        CppSource.AppendLine($"    return AgentEngine::Detail::TypeAccess<{Owner}>::Adopt(std::move(Object));");
                        CppSource.AppendLine("}");
                        string AdoptProxy = TypeScriptAdoptProxyName(Module, TSIndex);
                        CppSource.AppendLine($"AgentEngine::DynamicObject {AdoptProxy}({Owner}* Object, void (*Destroy)(void*))");
                        CppSource.AppendLine("{");
                        CppSource.AppendLine($"    return AgentEngine::Detail::TypeAccess<{Owner}>::AdoptProxy(Object, Destroy);");
                        CppSource.AppendLine("}");
                    }
                }
            }

            CppSource.AppendLine($"AgentEngine::RegistrationResult Register{Module}Types(AgentEngine::TypeRegistry& Registry)\n{{");
            foreach (var NativeType in Types)
            {
                CppSource.AppendLine($"    if (auto Status = Registry.Add(AgentEngine::Detail::TypeAccess<::{NativeType.Name}>::Describe()); !Status) return Status;");
            }
            CppSource.AppendLine("    return {};\n}");
            if (Commands.Count == 0)
            {
                return CppSource.ToString();
            }

            CppSource.AppendLine($"AgentEngine::RegistrationResult Register{Module}CLI(AgentEngine::CommandRegistry& Registry)\n{{");
            CppSource.AppendLine("    std::vector<AgentEngine::Command> Entries;");
            foreach (var Entry in Commands.OrderBy(Candidate => Candidate.Category, StringComparer.Ordinal)
                                            .ThenBy(Candidate => Candidate.Name, StringComparer.Ordinal))
            {
                var Flags = Entry.Parameters.Select(MakeFlag).ToArray();
                if (Flags.Distinct().Count() != Flags.Length || Flags.Contains("--json"))
                {
                    Console.Error.WriteLine($"{Entry.Origin}: duplicate or reserved parameter flag");
                    return null;
                }
                CppSource.AppendLine($"    Entries.push_back({{{MakeLiteral(Entry.Category)}, {MakeLiteral(Entry.Name)},");
                CppSource.AppendLine($"        {MakeLiteral(Entry.Description)}, {MakeLiteral(Entry.Function)}, {MakeLiteral(Entry.Origin)}, {{");
                for (int Index = 0; Index < Flags.Length; Index++)
                {
                    var Parameter = Entry.ParameterInfo[Index];
                    // Format 是字段值而不是初始化列表，因此对象格式在此单独展开。
                    string FormatValue = Parameter.ObjectType is string ObjectType ? $"::AgentEngine::ObjectResolver<{ObjectType}>::Format" : "\"\"";
                    CppSource.AppendLine($"            {{{MakeLiteral(Flags[Index])}, {MakeLiteral(Entry.Parameters[Index])}, {FormatValue}, {CppValueType(Parameter.Kind)}, {CppStringList(Parameter.EnumValues)}, {(Parameter.DefaultValue == null ? "true" : "false")}, {MakeLiteral(Parameter.DefaultValue ?? "")}}},");
                }
                CppSource.AppendLine($"        }}, {(Entry.bReturnsVoid ? "true" : "false")},");
                CppSource.AppendLine("        [](const AgentEngine::CommandContext& Context, std::span<const std::string> Args) -> AgentEngine::InvocationResult {");
                // 在进入用户函数前完成所有对象解析，失败时携带具体参数名返回。
                var Arguments = new List<string>();
                for (int Index = 0; Index < Flags.Length; Index++)
                {
                    var Parameter = Entry.ParameterInfo[Index];
                    if (Parameter.ObjectType is string NativeType)
                    {
                        CppSource.AppendLine($"            auto* Object{Index} = ::AgentEngine::ObjectResolver<{NativeType}>::Resolve(Context, Args[{Index}]);");
                        CppSource.AppendLine($"            if (!Object{Index}) return std::unexpected(AgentEngine::CommandError{{{MakeLiteral(Flags[Index])}, \"Unknown object identifier\", AgentEngine::CommandErrorKind::ObjectNotFound}});");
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
                            FValueKind.Boolean => $"AgentEngine::Detail::ParseBoolean(Args[{Index}], {MakeLiteral(Flags[Index])})",
                            FValueKind.Integer => $"AgentEngine::Detail::ParseInteger<{ValueTypeName(Parameter.NativeType)}>(Args[{Index}], {MakeLiteral(Flags[Index])})",
                            FValueKind.Number => $"AgentEngine::Detail::ParseNumber<{ValueTypeName(Parameter.NativeType)}>(Args[{Index}], {MakeLiteral(Flags[Index])})",
                            FValueKind.Enum => $"AgentEngine::Detail::ParseEnum(Args[{Index}], {MakeLiteral(Flags[Index])}, {CppEnumValues(Parameter.NativeType, Parameter.EnumValues)})",
                            _ => throw new InvalidOperationException("Unsupported CLI parameter")
                        };
                        CppSource.AppendLine($"            auto Value{Index} = {Parser};");
                        CppSource.AppendLine($"            if (!Value{Index}) return std::unexpected(Value{Index}.error());");
                        Arguments.Add($"*Value{Index}");
                    }
                }
                // CLI 名字选择的是特定声明，即使同名函数可以接受相同的外部输入也要精确取址。
                string ReturnType = Entry.ReturnType;
                string Signature = $"{ReturnType} (*)({string.Join(", ", Entry.NativeParameters)})";
                string Target = Entry.HelperName == null ? Entry.Function :
                    $"AgentEngine::Detail::TypeAccess<::{Entry.OwnerType}>::{Entry.HelperName}";
                string Call = $"static_cast<{Signature}>(&::{Target})({string.Join(", ", Arguments)})";
                string Formatter = ResultFormatter(Entry.ResultInfo);
                if (ReturnType.StartsWith("std::expected", StringComparison.Ordinal))
                {
                    CppSource.AppendLine(Formatter.Length == 0
                        ? $"            return AgentEngine::AdaptResult({Call});"
                        : $"            return AgentEngine::AdaptResult({Call}{Formatter});");
                }
                else if (Entry.bReturnsVoid)
                {
                    CppSource.AppendLine($"            {Call};\n            return {{}};");
                }
                else if (Formatter.Length == 0)
                {
                    CppSource.AppendLine($"            return {Call};");
                }
                else
                {
                    CppSource.AppendLine($"            return {Formatter[2..]}({Call});");
                }
                CppSource.AppendLine("        }, " + CppValueType(Entry.ResultInfo.Kind) + ", " +
                                     CppStringList(Entry.ResultInfo.EnumValues) + "});");
            }
            return CppSource.AppendLine("    return Registry.Add(Entries);\n}").ToString();
        }
    }
}
