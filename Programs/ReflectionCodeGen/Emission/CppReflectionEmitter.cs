using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>将扫描结果转换为头文件宏和显式注册单元，输出路径由构建工具管理。</summary>
    internal static class CppReflectionEmitter
    {
        internal static string TypeScriptDescribeName(string Module, int Index) => $"Describe{Module}TypeScriptType{Index}";
        internal static string TypeScriptAdoptName(string Module, int Index) => $"Adopt{Module}TypeScriptType{Index}";
        internal static string TypeScriptAdoptProxyName(string Module, int Index) => $"AdoptProxy{Module}TypeScriptType{Index}";

        // 生成单个显式注册入口，宿主通过符号引用保留静态库中的注册代码。
        public static string? Emit(string Module, IReadOnlyList<string> Headers, IReadOnlyList<FCommand> Commands, IReadOnlyList<FReflectedType> Types,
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
                        return null;
                    ++Index;
                }
            }
            var CppSource = new StringBuilder("#include <memory>\n#include <new>\n#include <type_traits>\n#include <utility>\n#include <AgentEngine/Reflection/Types.h>\n#include <AgentEngine/Reflection/Annotations.h>\n");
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
                CppSource.AppendLine($"        AgentEngine::TypeInfo Info{{{CppFormat.Literal(NativeType.Name)}, AgentEngine::TypeKind::{NativeType.Kind}, {CppFormat.Literal(NativeType.Bases.FirstOrDefault() ?? "")},");
                CppSource.AppendLine("        {");
                foreach (var Field in NativeType.Properties)
                {
                    string Access = Field.bReadOnly ? "true" : "false";
                    CppSource.AppendLine($"            AgentEngine::Document(AgentEngine::BindProperty<{Owner}, &{Owner}::{Field.Name}, {Access}>(" +
                        $"{CppFormat.Literal(Field.Name)}, {CppFormat.Literal(Field.Type)}), {CppFormat.Literal(Field.Description)}),");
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
                    CppSource.AppendLine($"            AgentEngine::Document(AgentEngine::BindMethod<{Method.Defaults}, {Pointer}>({CppFormat.Literal(Method.Name)}, " +
                        $"{CppFormat.Literal(Method.Type)}{Fallback}), {CppFormat.Literal(Method.Description)}),");
                }
                CppSource.AppendLine($"        }}, {CppFormat.FormatPairs(NativeType.Values)}, typeid({Owner}), {{");
                foreach (string Base in NativeType.Bases)
                {
                    // 转换在友元作用域中完成，也适用于受保护和私有继承。
                    CppSource.AppendLine($"            {{{CppFormat.Literal(Base)}, [](const AgentEngine::ObjectView& View) {{");
                    CppSource.AppendLine($"                if (auto* Object = View.Mutable<{Owner}>())");
                    CppSource.AppendLine($"                    return AgentEngine::ObjectView(static_cast<::{Base}&>(*Object));");
                    CppSource.AppendLine($"                return AgentEngine::ObjectView(static_cast<const ::{Base}&>(*View.Read<{Owner}>()));");
                    CppSource.AppendLine($"            }}, {(NativeType.VirtualBases?.Contains(Base) == true ? "true" : "false")}}},");
                }
                CppSource.AppendLine("        }, {");
                foreach (var Constructor in NativeType.Constructors)
                {
                    // 构造与销毁都在类型专属友元内生成，允许私有构造、析构及不可移动类型。
                    string Parameters = string.Concat(Constructor.Parameters.Select(Type => ", " + Type));
                    CppSource.AppendLine($"            AgentEngine::BindConstructor<{Constructor.Defaults}{Parameters}>(" +
                        $"{CppFormat.Literal(Constructor.Signature)}, []<class T = {Owner}>(auto&&... Values) -> AgentEngine::CreationResult {{");
                    // 仅在省略实参时补入选中声明的默认字面量，避免短参数列表重新选重载。
                    for (int Missing = 0; Missing <= Constructor.DefaultValues.Length; ++Missing)
                    {
                        string Arguments = "Values..." + (Missing == 0 ? "" :
                            ", " + string.Join(", ", Constructor.DefaultValues.TakeLast(Missing)));
                        string Condition = Constructor.DefaultValues.Length == 0 ? "true" :
                            $"sizeof...(Values) == {Constructor.Parameters.Length - Missing}";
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
                    CppSource.AppendLine($"            AgentEngine::BindEnumEntry({CppFormat.Literal(Item.Name)}, {Owner}::{Item.Name}),");
                }
                CppSource.AppendLine("        }};");
                // 枚举没有对象表示。具体类型的公开默认构造在友元 Describe 内绑定，私有构造仍由显式构造函数覆盖。
                if (NativeType.Kind != "Enum")
                {
                    // Describe 本身不是模板。立即调用的泛型 lambda 让 if constexpr 丢弃不可默认构造的分支。
                    CppSource.AppendLine($"        [&Info]<class T = {Owner}>()");
                    CppSource.AppendLine("        {");
                    CppSource.AppendLine("            if constexpr (std::is_default_constructible_v<T> && !std::is_abstract_v<T> && (!std::is_polymorphic_v<T> || std::has_virtual_destructor_v<T>) && requires(T* P) { new (std::nothrow) T(); delete P; })");
                    CppSource.AppendLine("            {");
                    CppSource.AppendLine("                Info.DefaultConstruct = []() -> AgentEngine::CreationResult");
                    CppSource.AppendLine("                {");
                    CppSource.AppendLine("                    auto* Object = new (std::nothrow) T();");
                    CppSource.AppendLine("                    if (!Object)");
                    CppSource.AppendLine("                        return std::unexpected(AgentEngine::ReflectionError::AllocationFailed);");
                    CppSource.AppendLine("                    return AgentEngine::DynamicObject(Object, [](void* Pointer) { delete static_cast<T*>(Pointer); });");
                    CppSource.AppendLine("                };");
                    CppSource.AppendLine("            }");
                    CppSource.AppendLine("        }();");
                }
                CppSource.AppendLine("        return Info;");
                CppSource.AppendLine("    }");
                foreach (var Command in Commands.Where(Entry => Entry.OwnerType == NativeType.Name && Entry.HelperName != null))
                    CppSource.Append(CliEmitter.EmitHelper(Command));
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
            CppSource.AppendLine("    (void)Registry;");
            foreach (var NativeType in Types)
            {
                CppSource.AppendLine($"    if (auto Status = Registry.Add(AgentEngine::Detail::TypeAccess<::{NativeType.Name}>::Describe()); !Status) return Status;");
            }
            CppSource.AppendLine("    return {};\n}");
            if (Commands.Count > 0)
                CppSource.Append(CliEmitter.EmitRegistration(Module, Commands));
            return CppSource.ToString();
        }
    }
}
