using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace AgentEngine.ReflectionCodeGen
{
    internal static class TsAdapterEmitter
    {
        private static readonly JsonSerializerOptions LiteralOptions = new()
        {
            Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping
        };

        private static string Literal(string Value) => JsonSerializer.Serialize(Value, LiteralOptions);

        private static string CppNamed(string NativeType)
        {
            string Type = NativeType.Trim();
            if (Type.Contains("::", StringComparison.Ordinal) && !Type.StartsWith("::", StringComparison.Ordinal))
                return "::" + Type;
            return Type;
        }

        private static string TypeIndex(FSType Type) => $"typeid({CppNamed(Type.ValueType)})";
        private static string CombinePath(string Prefix, string Name) => Prefix.Length == 0 ? Name : Prefix + "." + Name;
        private static string Bool(bool Value) => Value ? "true" : "false";
        private static string CppQualified(string NativeName) => "::" + NativeName;

        // 规范类型拼写可能带前导 const；只给底层限定名补全局限定。
        private static string CppType(string NativeType)
        {
            string Type = NativeType.Trim();
            if (Type.StartsWith("const ", StringComparison.Ordinal))
                return "const " + CppNamed(Type[6..].TrimStart());
            return CppNamed(Type);
        }
        private static string ProxyName(FSTSType Type, int TypeIndex) =>
            "TSProxy_" + Regex.Replace(Type.NativeName.Replace("::", "_", StringComparison.Ordinal), @"[^A-Za-z0-9_]", "_") +
            "_" + TypeIndex;

        private static bool IsClassHandle(FSType Type) => Type.Kind == FTSTypeKind.Class && !Type.UniquePtr;

        private static string ChildStorageType(FSType Child) => IsClassHandle(Child)
            ? (Child.ReadOnly ? "const " : "") + CppNamed(Child.ValueType) + " *"
            : CppNamed(Child.ValueType);

        private static string ChildFromAny(FSType Child, string Input, string Context)
        {
            if (IsClassHandle(Child))
            {
                string Helper = Child.ReadOnly ? "TSReadOnlyChildObject" : "TSMutableChildObject";
                return $"{Helper}<{CppNamed(Child.ValueType)}>({Input}, {Literal(Context)})";
            }
            return $"TSChildValue<{CppNamed(Child.ValueType)}>({Input}, {Literal(Context)})";
        }

        private static string ChildToAny(FSType Child, string Value) => IsClassHandle(Child)
            ? $"AgentEngine::Interop::Borrow({Value}, {Bool(Child.ReadOnly)})"
            : $"std::any(static_cast<{ChildStorageType(Child)}>({Value}))";

        private static string ValueRefCode(FSType Child) => IsClassHandle(Child)
            ? $"TI::ValueRef{{typeid({CppNamed(Child.ValueType)}), true}}"
            : $"TI::ValueRef{{typeid({CppNamed(Child.ValueType)}), false}}";

        private static string DescriptorKindName(FTSTypeKind Kind) => Kind switch
        {
            FTSTypeKind.Optional => "Optional",
            FTSTypeKind.Sequence => "Sequence",
            FTSTypeKind.FixedArray => "FixedArray",
            FTSTypeKind.Map => "Map",
            FTSTypeKind.Set => "Set",
            FTSTypeKind.ByteBuffer => "Bytes",
            FTSTypeKind.Variant => "Variant",
            _ => throw new InvalidOperationException("Not a composite TypeScript type")
        };

        private static List<FSType> CollectDescriptors(FSTypeScriptModule Data)
        {
            var Ordered = new List<FSType>();
            var Seen = new HashSet<string>(StringComparer.Ordinal);
            void Visit(FSType Type)
            {
                if (Type.Element != null)
                    Visit(Type.Element);
                if (Type.Key != null)
                    Visit(Type.Key);
                if (Type.Value != null)
                    Visit(Type.Value);
                if (Type.Alternatives != null)
                    foreach (var Alternative in Type.Alternatives)
                        Visit(Alternative);
                if ((Type.Kind is FTSTypeKind.Optional or FTSTypeKind.Sequence or FTSTypeKind.FixedArray or
                    FTSTypeKind.Map or FTSTypeKind.Set or FTSTypeKind.ByteBuffer or FTSTypeKind.Variant) &&
                    Seen.Add(Type.ValueType))
                    Ordered.Add(Type);
            }
            foreach (var Type in Data.Types)
            {
                foreach (var Property in Type.Properties)
                    Visit(Property.Type);
                foreach (var Method in Type.Methods)
                {
                    Visit(Method.ReturnType);
                    foreach (var Parameter in Method.Parameters)
                        Visit(Parameter.Type);
                }
                foreach (var Constructor in Type.Constructors)
                    foreach (var Parameter in Constructor.Parameters)
                        Visit(Parameter.Type);
            }
            foreach (var Function in Data.Functions)
            {
                Visit(Function.ReturnType);
                foreach (var Parameter in Function.Parameters)
                    Visit(Parameter.Type);
            }
            foreach (var Value in Data.StaticValues)
                Visit(Value.Type);
            foreach (var Delegate in Data.Delegates)
            {
                Visit(Delegate.ReturnType);
                foreach (var Parameter in Delegate.Parameters)
                    Visit(Parameter.Type);
            }
            return Ordered;
        }

        private static string GenerateDescriptorRegistration(FSType Type)
        {
            var Result = new StringBuilder();
            string Native = CppNamed(Type.ValueType);
            Result.AppendLine("    {");
            Result.AppendLine("        auto Descriptor = TI::ValueDescriptor{};");
            Result.AppendLine($"        Descriptor.Kind = TI::ValueKind::{DescriptorKindName(Type.Kind)};");
            Result.AppendLine($"        Descriptor.NativeType = typeid({Native});");
            switch (Type.Kind)
            {
                case FTSTypeKind.Optional:
                {
                    var Child = Type.Element!;
                    string Storage = ChildStorageType(Child);
                    Result.AppendLine($"        Descriptor.Element = {ValueRefCode(Child)};");
                    Result.AppendLine("        Descriptor.MakeNone = []() -> std::any");
                    Result.AppendLine("        {");
                    Result.AppendLine($"            return std::any(std::optional<{Storage}>{{}});");
                    Result.AppendLine("        };");
                    Result.AppendLine("        Descriptor.MakeSome = [](const std::any& Input) -> std::any");
                    Result.AppendLine("        {");
                    if (IsClassHandle(Child))
                    {
                        Result.AppendLine($"            {(Child.ReadOnly ? "const " : "")}auto* Value = {ChildFromAny(Child, "Input", "optional value")};");
                        Result.AppendLine($"            return std::any(std::optional<{Storage}>(Value));");
                    }
                    else
                        Result.AppendLine($"            return std::any(std::optional<{Storage}>({ChildFromAny(Child, "Input", "optional value")}));");
                    Result.AppendLine("        };");
                    Result.AppendLine("        Descriptor.HasValue = [](const std::any& Input) -> bool");
                    Result.AppendLine("        {");
                    Result.AppendLine($"            auto* Value = std::any_cast<{Native}>(&Input);");
                    Result.AppendLine("            if (!Value) throw std::runtime_error(\"Optional value type mismatch\");");
                    Result.AppendLine("            return Value->has_value();");
                    Result.AppendLine("        };");
                    Result.AppendLine("        Descriptor.GetValue = [](const std::any& Input) -> std::any");
                    Result.AppendLine("        {");
                    Result.AppendLine($"            auto* Value = std::any_cast<{Native}>(&Input);");
                    Result.AppendLine("            if (!Value) throw std::runtime_error(\"Optional value type mismatch\");");
                    Result.AppendLine("            if (!Value->has_value()) throw std::runtime_error(\"Optional value is empty\");");
                    Result.AppendLine($"            return {ChildToAny(Child, "Value->value()")};");
                    Result.AppendLine("        };");
                    break;
                }
                case FTSTypeKind.Sequence:
                case FTSTypeKind.FixedArray:
                {
                    var Child = Type.Element!;
                    Result.AppendLine($"        Descriptor.Element = {ValueRefCode(Child)};");
                    if (Type.Kind == FTSTypeKind.FixedArray)
                        Result.AppendLine($"        Descriptor.FixedSize = {Type.FixedSize};");
                    Result.AppendLine("        Descriptor.MakeSequence = [](std::span<const std::any> Values) -> std::any");
                    Result.AppendLine("        {");
                    if (Type.Kind == FTSTypeKind.FixedArray)
                    {
                        Result.AppendLine($"            if (Values.size() != {Type.FixedSize}) throw AgentEngine::Interop::Error(\"INVALID_VALUE\", \"Fixed array requires {Type.FixedSize} elements\");");
                        Result.AppendLine("            auto Result = [&]<std::size_t... Index>(std::index_sequence<Index...>)");
                        Result.AppendLine("            {");
                        Result.AppendLine($"                return std::array<{ChildStorageType(Child)}, {Type.FixedSize}>{{{ChildFromAny(Child, "Values[Index]", "array element")}...}};");
                        Result.AppendLine($"            }}(std::make_index_sequence<{Type.FixedSize}>{{}});");
                    }
                    else
                    {
                        Result.AppendLine($"            {Native} Result;");
                        Result.AppendLine("            for (const auto& Item : Values)");
                        Result.AppendLine($"                Result.push_back({ChildFromAny(Child, "Item", "sequence element")});");
                    }
                    Result.AppendLine("            return std::any(std::move(Result));");
                    Result.AppendLine("        };");
                    Result.AppendLine("        Descriptor.GetSequence = [](const std::any& Input) -> std::vector<std::any>");
                    Result.AppendLine("        {");
                    Result.AppendLine($"            auto* Value = std::any_cast<{Native}>(&Input);");
                    Result.AppendLine("            if (!Value) throw std::runtime_error(\"Sequence value type mismatch\");");
                    Result.AppendLine("            std::vector<std::any> Result;");
                    Result.AppendLine("            Result.reserve(Value->size());");
                    Result.AppendLine("            for (const auto& Item : *Value)");
                    Result.AppendLine($"                Result.push_back({ChildToAny(Child, "Item")});");
                    Result.AppendLine("            return Result;");
                    Result.AppendLine("        };");
                    break;
                }
                case FTSTypeKind.Map:
                {
                    var Key = Type.Key!;
                    var Value = Type.Value!;
                    Result.AppendLine($"        Descriptor.Key = {ValueRefCode(Key)};");
                    Result.AppendLine($"        Descriptor.Value = {ValueRefCode(Value)};");
                    Result.AppendLine("        Descriptor.MakeMap = [](std::span<const std::pair<std::any, std::any>> Values) -> std::any");
                    Result.AppendLine("        {");
                    Result.AppendLine($"            {Native} Result;");
                    Result.AppendLine("            for (const auto& Item : Values)");
                    Result.AppendLine($"                Result.emplace({ChildFromAny(Key, "Item.first", "map key")}, {ChildFromAny(Value, "Item.second", "map value")});");
                    Result.AppendLine("            return std::any(std::move(Result));");
                    Result.AppendLine("        };");
                    Result.AppendLine("        Descriptor.GetMap = [](const std::any& Input) -> std::vector<std::pair<std::any, std::any>>");
                    Result.AppendLine("        {");
                    Result.AppendLine($"            auto* Value = std::any_cast<{Native}>(&Input);");
                    Result.AppendLine("            if (!Value) throw std::runtime_error(\"Map value type mismatch\");");
                    Result.AppendLine("            std::vector<std::pair<std::any, std::any>> Result;");
                    Result.AppendLine("            Result.reserve(Value->size());");
                    Result.AppendLine("            for (const auto& [EntryKey, EntryValue] : *Value)");
                    Result.AppendLine($"                Result.emplace_back({ChildToAny(Key, "EntryKey")}, {ChildToAny(Value, "EntryValue")});");
                    Result.AppendLine("            return Result;");
                    Result.AppendLine("        };");
                    break;
                }
                case FTSTypeKind.Set:
                {
                    var Child = Type.Element!;
                    Result.AppendLine($"        Descriptor.Element = {ValueRefCode(Child)};");
                    Result.AppendLine("        Descriptor.MakeSet = [](std::span<const std::any> Values) -> std::any");
                    Result.AppendLine("        {");
                    Result.AppendLine($"            {Native} Result;");
                    Result.AppendLine("            for (const auto& Item : Values)");
                    Result.AppendLine($"                Result.insert({ChildFromAny(Child, "Item", "set element")});");
                    Result.AppendLine("            return std::any(std::move(Result));");
                    Result.AppendLine("        };");
                    Result.AppendLine("        Descriptor.GetSet = [](const std::any& Input) -> std::vector<std::any>");
                    Result.AppendLine("        {");
                    Result.AppendLine($"            auto* Value = std::any_cast<{Native}>(&Input);");
                    Result.AppendLine("            if (!Value) throw std::runtime_error(\"Set value type mismatch\");");
                    Result.AppendLine("            std::vector<std::any> Result;");
                    Result.AppendLine("            Result.reserve(Value->size());");
                    Result.AppendLine("            for (const auto& Item : *Value)");
                    Result.AppendLine($"                Result.push_back({ChildToAny(Child, "Item")});");
                    Result.AppendLine("            return Result;");
                    Result.AppendLine("        };");
                    break;
                }
                case FTSTypeKind.ByteBuffer:
                {
                    Result.AppendLine($"        Descriptor.bBytesView = {Bool(Type.ByteView)};");
                    Result.AppendLine("        Descriptor.MakeBytes = [](AgentEngine::FByteSpan Input) -> std::any");
                    Result.AppendLine("        {");
                    if (Type.ByteView)
                        Result.AppendLine("            return std::any(std::span<const std::byte>(Input.data(), Input.size()));");
                    else if (Native.Contains("FByteBuffer", StringComparison.Ordinal))
                        Result.AppendLine($"            return std::any({Native}(Input));");
                    else
                        Result.AppendLine("            return std::any(std::vector<std::byte>(Input.begin(), Input.end()));");
                    Result.AppendLine("        };");
                    Result.AppendLine("        Descriptor.GetBytes = [](const std::any& Input) -> AgentEngine::FByteSpan");
                    Result.AppendLine("        {");
                    Result.AppendLine($"            auto* Value = std::any_cast<{Native}>(&Input);");
                    Result.AppendLine("            if (!Value) throw std::runtime_error(\"Byte buffer value type mismatch\");");
                    if (Type.ByteView)
                        Result.AppendLine("            return *Value;");
                    else if (Native.Contains("FByteBuffer", StringComparison.Ordinal))
                        Result.AppendLine("            return AgentEngine::FByteSpan(Value->Data(), Value->Size());");
                    else
                        Result.AppendLine("            return AgentEngine::FByteSpan(Value->data(), Value->size());");
                    Result.AppendLine("        };");
                    break;
                }
                case FTSTypeKind.Variant:
                {
                    var Alternatives = Type.Alternatives!;
                    Result.AppendLine($"        Descriptor.Alternatives = {{{string.Join(", ", Alternatives.Select(ValueRefCode))}}};");
                    Result.AppendLine("        Descriptor.MakeVariant = [](std::size_t Index, const std::any& Input) -> std::any");
                    Result.AppendLine("        {");
                    Result.AppendLine("            switch (Index)");
                    Result.AppendLine("            {");
                    for (int Index = 0; Index < Alternatives.Length; ++Index)
                    {
                        var Alternative = Alternatives[Index];
                        Result.AppendLine($"            case {Index}:");
                        if (Alternative.Kind == FTSTypeKind.Monostate)
                            Result.AppendLine($"                return std::any({Native}{{std::in_place_index<{Index}>}});");
                        else
                            Result.AppendLine($"                return std::any({Native}{{std::in_place_index<{Index}>, {ChildFromAny(Alternative, "Input", "variant value")}}});");
                    }
                    Result.AppendLine("            default: throw std::runtime_error(\"Invalid variant alternative index\");");
                    Result.AppendLine("            }");
                    Result.AppendLine("        };");
                    Result.AppendLine("        Descriptor.GetVariantIndex = [](const std::any& Input) -> std::size_t");
                    Result.AppendLine("        {");
                    Result.AppendLine($"            auto* Value = std::any_cast<{Native}>(&Input);");
                    Result.AppendLine("            if (!Value) throw std::runtime_error(\"Variant value type mismatch\");");
                    Result.AppendLine("            return static_cast<std::size_t>(Value->index());");
                    Result.AppendLine("        };");
                    Result.AppendLine("        Descriptor.GetVariantValue = [](const std::any& Input) -> std::any");
                    Result.AppendLine("        {");
                    Result.AppendLine($"            auto* Value = std::any_cast<{Native}>(&Input);");
                    Result.AppendLine("            if (!Value) throw std::runtime_error(\"Variant value type mismatch\");");
                    Result.AppendLine("            switch (Value->index())");
                    Result.AppendLine("            {");
                    for (int Index = 0; Index < Alternatives.Length; ++Index)
                    {
                        var Alternative = Alternatives[Index];
                        Result.AppendLine($"            case {Index}:");
                        if (Alternative.Kind == FTSTypeKind.Monostate)
                            Result.AppendLine("                return {};");
                        else
                            Result.AppendLine($"                return {ChildToAny(Alternative, $"std::get<{Index}>(*Value)")};");
                    }
                    Result.AppendLine("            default: throw std::runtime_error(\"Invalid variant alternative index\");");
                    Result.AppendLine("            }");
                    Result.AppendLine("        };");
                    break;
                }
            }
            Result.AppendLine("        Collect(Registry.AddDescriptor(std::move(Descriptor)));");
            Result.AppendLine("    }");
            return Result.ToString();
        }

        public static string? EmitAdapter(string Module, FSTypeScriptModule Data, IReadOnlyList<string> Headers,
            out List<FSTSFunction> AccessorFunctions)
        {
            AccessorFunctions = [];
            if (Data.Types.Length == 0 && Data.Functions.Length == 0 && Data.StaticValues.Length == 0 && Data.Delegates.Length == 0)
            {
                return "// Generated by AgentHeaderTool. Do not edit.\n" +
                    "#include <AgentEngine/Interop/Registry.h>\n\n" +
                    $"AgentEngine::RegistrationResult Register{Module}TS(AgentEngine::Interop::Registry& Registry)\n{{\n    return {{}};\n}}\n";
            }

            var Descriptors = CollectDescriptors(Data);
            var Cpp = new StringBuilder();
            Cpp.AppendLine("// Generated by AgentHeaderTool. Do not edit.");
            Cpp.AppendLine("#include <AgentEngine/Interop/Registry.h>");
            Cpp.AppendLine("#include <AgentEngine/Core/Memory/ByteBuffer.h>");
            Cpp.AppendLine("#include <algorithm>");
            Cpp.AppendLine("#include <any>");
            Cpp.AppendLine("#include <array>");
            Cpp.AppendLine("#include <expected>");
            Cpp.AppendLine("#include <functional>");
            Cpp.AppendLine("#include <limits>");
            Cpp.AppendLine("#include <map>");
            Cpp.AppendLine("#include <memory>");
            Cpp.AppendLine("#include <optional>");
            Cpp.AppendLine("#include <set>");
            Cpp.AppendLine("#include <stdexcept>");
            Cpp.AppendLine("#include <string>");
            Cpp.AppendLine("#include <type_traits>");
            Cpp.AppendLine("#include <utility>");
            Cpp.AppendLine("#include <variant>");
            Cpp.AppendLine("#include <vector>");
            foreach (string Header in Headers)
                Cpp.AppendLine($"#include \"{Header.Replace('\\', '/')}\"");
            Cpp.AppendLine();
            for (int TypeIndex = 0; TypeIndex < Data.Types.Length; ++TypeIndex)
            {
                var Type = Data.Types[TypeIndex];
                if (Type.Kind == "Class")
                    Cpp.AppendLine($"AgentEngine::DynamicObject {CppReflectionEmitter.TypeScriptAdoptName(Module, TypeIndex)}(std::unique_ptr<{CppNamed(Type.NativeName)}> Object);");
                if (Type.Subclassable)
                    Cpp.AppendLine($"AgentEngine::DynamicObject {CppReflectionEmitter.TypeScriptAdoptProxyName(Module, TypeIndex)}({CppQualified(Type.NativeName)}* Object, void (*Destroy)(void*));");
            }
            if (Data.Types.Any(Type => Type.Kind == "Class"))
                Cpp.AppendLine();
            Cpp.AppendLine("namespace");
            Cpp.AppendLine("{");
            Cpp.AppendLine("    template<class T>");
            Cpp.AppendLine("    AgentEngine::Detail::Stored<T> TSArgument(std::span<const std::any> Args, std::size_t Index)");
            Cpp.AppendLine("    {");
            Cpp.AppendLine("        if (Index >= Args.size()) throw std::runtime_error(\"Missing TypeScript argument\");");
            Cpp.AppendLine("        try { return std::any_cast<AgentEngine::Detail::Stored<T>>(Args[Index]); }");
            Cpp.AppendLine("        catch (const std::bad_any_cast&) { throw std::runtime_error(\"TypeScript argument type mismatch\"); }");
            Cpp.AppendLine("    }");
            Cpp.AppendLine();
            Cpp.AppendLine("    template<class T>");
            Cpp.AppendLine("    const AgentEngine::Interop::NativeObject& TSObjectArgument(");
            Cpp.AppendLine("        std::span<const std::any> Args, std::size_t Index, bool bMutable, std::string_view Name = {})");
            Cpp.AppendLine("    {");
            Cpp.AppendLine("        if (Index >= Args.size()) throw AgentEngine::Interop::Error(\"INVALID_VALUE\", std::string(\"Missing object argument \") + std::string(Name));");
            Cpp.AppendLine("        auto* Handle = std::any_cast<AgentEngine::Interop::NativeObject>(&Args[Index]);");
            Cpp.AppendLine("        if (!Handle || (Handle->Pointer && Handle->Type != typeid(T)) || (!Handle->Pointer && Handle->Type != typeid(T) && Handle->Type != typeid(void)))");
            Cpp.AppendLine("            throw AgentEngine::Interop::Error(\"INVALID_VALUE\", std::string(\"Object argument type mismatch: \") + std::string(Name));");
            Cpp.AppendLine("        if (bMutable && Handle->ReadOnly && Handle->Pointer)");
            Cpp.AppendLine("            throw AgentEngine::Interop::Error(\"INVALID_VALUE\", std::string(\"Object argument is read-only: \") + std::string(Name));");
            Cpp.AppendLine("        return *Handle;");
            Cpp.AppendLine("    }");
            Cpp.AppendLine();
            Cpp.AppendLine("    template<class T>");
            Cpp.AppendLine("    bool TSScalarArgumentType(std::span<const std::any> Args, std::size_t Index)");
            Cpp.AppendLine("    {");
            Cpp.AppendLine("        return Index < Args.size() && std::any_cast<AgentEngine::Detail::Stored<T>>(&Args[Index]) != nullptr;");
            Cpp.AppendLine("    }");
            Cpp.AppendLine();
            Cpp.AppendLine("    template<class T>");
            Cpp.AppendLine("    bool TSObjectArgumentType(std::span<const std::any> Args, std::size_t Index)");
            Cpp.AppendLine("    {");
            Cpp.AppendLine("        if (Index >= Args.size()) return false;");
            Cpp.AppendLine("        auto* Handle = std::any_cast<AgentEngine::Interop::NativeObject>(&Args[Index]);");
            Cpp.AppendLine("        return Handle && (Handle->Pointer ? Handle->Type == typeid(T) :");
            Cpp.AppendLine("            (Handle->Type == typeid(T) || Handle->Type == typeid(void)));");
            Cpp.AppendLine("    }");
            Cpp.AppendLine();
            Cpp.AppendLine("    template<class T>");
            Cpp.AppendLine("    T TSChildValue(const std::any& Input, std::string_view Context)");
            Cpp.AppendLine("    {");
            Cpp.AppendLine("        if (auto* Value = std::any_cast<T>(&Input))");
            Cpp.AppendLine("            return *Value;");
            Cpp.AppendLine("        throw AgentEngine::Interop::Error(\"INVALID_VALUE\", \"Value type mismatch: \" + std::string(Context));");
            Cpp.AppendLine("    }");
            Cpp.AppendLine();
            Cpp.AppendLine("    template<class T>");
            Cpp.AppendLine("    T* TSMutableChildObject(const std::any& Input, std::string_view Context)");
            Cpp.AppendLine("    {");
            Cpp.AppendLine("        auto* Handle = std::any_cast<AgentEngine::Interop::NativeObject>(&Input);");
            Cpp.AppendLine("        if (!Handle)");
            Cpp.AppendLine("            throw AgentEngine::Interop::Error(\"INVALID_VALUE\", \"Object type mismatch: \" + std::string(Context));");
            Cpp.AppendLine("        if (!Handle->Pointer)");
            Cpp.AppendLine("            return nullptr;");
            Cpp.AppendLine("        if (Handle->Type != typeid(T))");
            Cpp.AppendLine("            throw AgentEngine::Interop::Error(\"INVALID_VALUE\", \"Object type mismatch: \" + std::string(Context));");
            Cpp.AppendLine("        if (Handle->ReadOnly)");
            Cpp.AppendLine("            throw AgentEngine::Interop::Error(\"INVALID_VALUE\", \"Object is read-only: \" + std::string(Context));");
            Cpp.AppendLine("        return static_cast<T*>(const_cast<void*>(Handle->Pointer));");
            Cpp.AppendLine("    }");
            Cpp.AppendLine();
            Cpp.AppendLine("    template<class T>");
            Cpp.AppendLine("    const T* TSReadOnlyChildObject(const std::any& Input, std::string_view Context)");
            Cpp.AppendLine("    {");
            Cpp.AppendLine("        auto* Handle = std::any_cast<AgentEngine::Interop::NativeObject>(&Input);");
            Cpp.AppendLine("        if (!Handle)");
            Cpp.AppendLine("            throw AgentEngine::Interop::Error(\"INVALID_VALUE\", \"Object type mismatch: \" + std::string(Context));");
            Cpp.AppendLine("        if (!Handle->Pointer)");
            Cpp.AppendLine("            return nullptr;");
            Cpp.AppendLine("        if (Handle->Type != typeid(T))");
            Cpp.AppendLine("            throw AgentEngine::Interop::Error(\"INVALID_VALUE\", \"Object type mismatch: \" + std::string(Context));");
            Cpp.AppendLine("        return static_cast<const T*>(Handle->Pointer);");
            Cpp.AppendLine("    }");
            Cpp.AppendLine();
            Cpp.AppendLine("    inline const char* TSReflectionError(AgentEngine::ReflectionError Error)");
            Cpp.AppendLine("    {");
            Cpp.AppendLine("        switch (Error)");
            Cpp.AppendLine("        {");
            Cpp.AppendLine("        case AgentEngine::ReflectionError::UnknownType: return \"unknown type\";");
            Cpp.AppendLine("        case AgentEngine::ReflectionError::UnknownMember: return \"unknown member\";");
            Cpp.AppendLine("        case AgentEngine::ReflectionError::ReadOnly: return \"read-only/const object\";");
            Cpp.AppendLine("        case AgentEngine::ReflectionError::ArgumentCount: return \"argument count mismatch\";");
            Cpp.AppendLine("        case AgentEngine::ReflectionError::TypeMismatch: return \"type mismatch\";");
            Cpp.AppendLine("        case AgentEngine::ReflectionError::AmbiguousOverload: return \"ambiguous overload\";");
            Cpp.AppendLine("        case AgentEngine::ReflectionError::AmbiguousMember: return \"ambiguous member\";");
            Cpp.AppendLine("        case AgentEngine::ReflectionError::NotConstructible: return \"not constructible\";");
            Cpp.AppendLine("        case AgentEngine::ReflectionError::InvalidObject: return \"invalid object\";");
            Cpp.AppendLine("        case AgentEngine::ReflectionError::AllocationFailed: return \"allocation failed\";");
            Cpp.AppendLine("        default: return \"reflection operation failed\";");
            Cpp.AppendLine("        }");
            Cpp.AppendLine("    }");
            Cpp.AppendLine();
            Cpp.AppendLine("    template<class T> struct TSIsExpected : std::false_type {};");
            Cpp.AppendLine("    template<class T, class E> struct TSIsExpected<std::expected<T, E>> : std::bool_constant<std::is_same_v<E, std::string>> {};");
            Cpp.AppendLine();
            Cpp.AppendLine("    template<class T> struct TSIsUniquePtr : std::false_type {};");
            Cpp.AppendLine("    template<class T, class D> struct TSIsUniquePtr<std::unique_ptr<T, D>> : std::true_type {};");
            Cpp.AppendLine();
            Cpp.AppendLine("    template<class T> struct TSAdoptType;");
            Cpp.AppendLine();
            Cpp.AppendLine("    template<bool bClassReference = false, class T>");
            Cpp.AppendLine("    std::any TSNormalize(T&& Value)");
            Cpp.AppendLine("    {");
            Cpp.AppendLine("        using U = std::remove_cvref_t<T>;");
            Cpp.AppendLine("        if constexpr (std::is_void_v<U>)");
            Cpp.AppendLine("            return {};");
            Cpp.AppendLine("        else if constexpr (std::is_pointer_v<U>)");
            Cpp.AppendLine("            return AgentEngine::Interop::Borrow(Value, std::is_const_v<std::remove_pointer_t<U>>);");
            Cpp.AppendLine("        else if constexpr (TSIsUniquePtr<U>::value)");
            Cpp.AppendLine("        {");
            Cpp.AppendLine("            using P = typename U::element_type;");
            Cpp.AppendLine("            if (!Value)");
            Cpp.AppendLine("                return AgentEngine::Interop::NativeObject{nullptr, typeid(P), false};");
            Cpp.AppendLine("            auto Owned = std::make_shared<AgentEngine::DynamicObject>(TSAdoptType<P>::Adopt(std::move(Value)));");
            Cpp.AppendLine("            auto* Pointer = Owned->template Get<P>();");
            Cpp.AppendLine("            return AgentEngine::Interop::NativeObject{Pointer, typeid(P), false, std::move(Owned)};");
            Cpp.AppendLine("        }");
            Cpp.AppendLine("        else if constexpr (bClassReference)");
            Cpp.AppendLine("            return AgentEngine::Interop::Borrow(&Value, std::is_const_v<std::remove_reference_t<T>>);");
            Cpp.AppendLine("        else");
            Cpp.AppendLine("            return std::any(Value);");
            Cpp.AppendLine("    }");
            Cpp.AppendLine();
            Cpp.AppendLine("    template<bool bClassReference = false, class Callable>");
            Cpp.AppendLine("    std::any TSInvoke(Callable&& Call)");
            Cpp.AppendLine("    {");
            Cpp.AppendLine("        using Result = std::invoke_result_t<Callable&>;");
            Cpp.AppendLine("        if constexpr (std::is_void_v<Result>)");
            Cpp.AppendLine("        {");
            Cpp.AppendLine("            Call();");
            Cpp.AppendLine("            return {};");
            Cpp.AppendLine("        }");
            Cpp.AppendLine("        else if constexpr (TSIsExpected<Result>::value)");
            Cpp.AppendLine("        {");
            Cpp.AppendLine("            auto Value = Call();");
            Cpp.AppendLine("            if (!Value) throw AgentEngine::Interop::Error(\"COMMAND_FAILED\", Value.error());");
            Cpp.AppendLine("            if constexpr (std::is_void_v<typename Result::value_type>)");
            Cpp.AppendLine("                return {};");
            Cpp.AppendLine("            else");
            Cpp.AppendLine("                return TSNormalize<bClassReference>(Value.value());");
            Cpp.AppendLine("        }");
            Cpp.AppendLine("        else");
            Cpp.AppendLine("            return TSNormalize<bClassReference>(Call());");
            Cpp.AppendLine("    }");
            Cpp.AppendLine();
            Cpp.AppendLine("    template<class T, bool bClassReference = false>");
            Cpp.AppendLine("    std::any TSNormalizeAny(const std::any& Input)");
            Cpp.AppendLine("    {");
            Cpp.AppendLine("        using U = std::remove_cvref_t<T>;");
            Cpp.AppendLine("        if constexpr (std::is_void_v<U>)");
            Cpp.AppendLine("            return {};");
            Cpp.AppendLine("        else if constexpr (TSIsExpected<U>::value)");
            Cpp.AppendLine("        {");
            Cpp.AppendLine("            auto* Value = std::any_cast<U>(&Input);");
            Cpp.AppendLine("            if (!Value) throw std::runtime_error(\"Native expected result type mismatch\");");
            Cpp.AppendLine("            if (!*Value) throw AgentEngine::Interop::Error(\"COMMAND_FAILED\", Value->error());");
            Cpp.AppendLine("            if constexpr (std::is_void_v<typename U::value_type>)");
            Cpp.AppendLine("                return {};");
            Cpp.AppendLine("            else");
            Cpp.AppendLine("                return TSNormalizeAny<typename U::value_type, bClassReference>(std::any(Value->value()));");
            Cpp.AppendLine("        }");
            Cpp.AppendLine("        else");
            Cpp.AppendLine("        {");
            Cpp.AppendLine("            if (auto* Value = std::any_cast<U>(&Input)) return TSNormalize<bClassReference>(*Value);");
            Cpp.AppendLine("            if constexpr (std::is_class_v<U> && !std::is_same_v<U, std::string>)");
            Cpp.AppendLine("            {");
            Cpp.AppendLine("                if (auto* Value = std::any_cast<std::reference_wrapper<U>>(&Input))");
            Cpp.AppendLine("                    return TSNormalize<bClassReference>(Value->get());");
            Cpp.AppendLine("            }");
            Cpp.AppendLine("            throw std::runtime_error(\"Native result type mismatch\");");
            Cpp.AppendLine("        }");
            Cpp.AppendLine("    }");
            Cpp.AppendLine("    template<class T>");
            Cpp.AppendLine("    T TSDelegateUnbox(std::any& Input)");
            Cpp.AppendLine("    {");
            Cpp.AppendLine("        using U = std::remove_cvref_t<T>;");
            Cpp.AppendLine("        if constexpr (std::is_pointer_v<U>)");
            Cpp.AppendLine("        {");
            Cpp.AppendLine("            auto* Native = std::any_cast<AgentEngine::Interop::NativeObject>(&Input);");
            Cpp.AppendLine("            if (!Native) throw std::runtime_error(\"Delegate result type mismatch\");");
            Cpp.AppendLine("            if (!Native->Pointer) return nullptr;");
            Cpp.AppendLine("            if (Native->Type != typeid(std::remove_pointer_t<U>)) throw std::runtime_error(\"Delegate result type mismatch\");");
            Cpp.AppendLine("            return static_cast<U>(const_cast<void*>(Native->Pointer));");
            Cpp.AppendLine("        }");
            Cpp.AppendLine("        else if constexpr (std::is_lvalue_reference_v<T>)");
            Cpp.AppendLine("        {");
            Cpp.AppendLine("            using V = std::remove_cvref_t<T>;");
            Cpp.AppendLine("            if constexpr (std::is_class_v<V> && !std::is_same_v<V, std::string>)");
            Cpp.AppendLine("            {");
            Cpp.AppendLine("                auto* Native = std::any_cast<AgentEngine::Interop::NativeObject>(&Input);");
            Cpp.AppendLine("                if (!Native || !Native->Pointer || Native->Type != typeid(V)) throw std::runtime_error(\"Delegate result type mismatch\");");
            Cpp.AppendLine("                return *static_cast<V*>(const_cast<void*>(Native->Pointer));");
            Cpp.AppendLine("            }");
            Cpp.AppendLine("            else");
            Cpp.AppendLine("            {");
            Cpp.AppendLine("                if (auto* Value = std::any_cast<V>(&Input)) return *Value;");
            Cpp.AppendLine("                if (auto* Value = std::any_cast<std::reference_wrapper<V>>(&Input)) return Value->get();");
            Cpp.AppendLine("                throw std::runtime_error(\"Delegate result type mismatch\");");
            Cpp.AppendLine("            }");
            Cpp.AppendLine("        }");
            Cpp.AppendLine("        else");
            Cpp.AppendLine("        {");
            Cpp.AppendLine("            if (auto* Value = std::any_cast<U>(&Input)) return *Value;");
            Cpp.AppendLine("            if constexpr (std::is_class_v<U> && !std::is_same_v<U, std::string>)");
            Cpp.AppendLine("            {");
            Cpp.AppendLine("                if (auto* Value = std::any_cast<std::reference_wrapper<U>>(&Input)) return Value->get();");
            Cpp.AppendLine("            }");
            Cpp.AppendLine("            throw std::runtime_error(\"Delegate result type mismatch\");");
            Cpp.AppendLine("        }");
            Cpp.AppendLine("    }");
            Cpp.AppendLine("}");
            Cpp.AppendLine();
            for (int TypeIndex = 0; TypeIndex < Data.Types.Length; ++TypeIndex)
            {
                var Type = Data.Types[TypeIndex];
                if (Type.Kind != "Class")
                    continue;
                string Owner = CppNamed(Type.NativeName);
                Cpp.AppendLine("namespace");
                Cpp.AppendLine("{");
                Cpp.AppendLine($"    template<> struct TSAdoptType<{Owner}>");
                Cpp.AppendLine("    {");
                Cpp.AppendLine($"        static AgentEngine::DynamicObject Adopt(std::unique_ptr<{Owner}> Value)");
                Cpp.AppendLine("        {");
                Cpp.AppendLine($"            return {CppReflectionEmitter.TypeScriptAdoptName(Module, TypeIndex)}(std::move(Value));");
                Cpp.AppendLine("        }");
                Cpp.AppendLine("    };");
                Cpp.AppendLine("}");
                Cpp.AppendLine();
            }
            Cpp.AppendLine("namespace TI = AgentEngine::Interop;");
            Cpp.AppendLine();
            if (Data.Delegates.Length > 0)
            {
                Cpp.AppendLine("namespace");
                Cpp.AppendLine("{");
                for (int DelegateIndex = 0; DelegateIndex < Data.Delegates.Length; ++DelegateIndex)
                    Cpp.Append(GenerateDelegateOps(Data.Delegates[DelegateIndex], DelegateIndex));
                Cpp.AppendLine("}");
                Cpp.AppendLine();
            }
            GenerateProxyClasses(Data, Cpp);
            for (int TypeIndex = 0; TypeIndex < Data.Types.Length; ++TypeIndex)
                Cpp.AppendLine($"AgentEngine::TypeInfo {CppReflectionEmitter.TypeScriptDescribeName(Module, TypeIndex)}();");
            if (Data.Types.Length > 0)
                Cpp.AppendLine();

            var Accessors = GenerateAccessorFunctions(Data, Cpp);
            if (Accessors == null)
                return null;
            AccessorFunctions = Accessors;
            var Functions = Data.Functions.Concat(Accessors).ToList();

            // 命名空间变量没有 C++ 类型所有者，生成仅含静态属性的描述供 TypeRegistry 查询。
            var TypeOwners = Data.Types.Select(Type => Type.NativeName).ToHashSet(StringComparer.Ordinal);
            var NamespaceValues = Data.StaticValues.Where(Value => Value.OwnerTSPath == null && Value.Constant &&
                !TypeOwners.Contains(Value.NativeOwner))
                .GroupBy(Value => Value.NativeOwner, StringComparer.Ordinal).ToArray();
            Cpp.AppendLine($"AgentEngine::RegistrationResult Register{Module}TS(TI::Registry& Registry)");
            Cpp.AppendLine("{");
            Cpp.AppendLine("    std::vector<std::string> Errors;");
            Cpp.AppendLine("    auto Collect = [&](auto Result) { if (!Result) Errors.push_back(Result.error()); };");
            for (int DelegateIndex = 0; DelegateIndex < Data.Delegates.Length; ++DelegateIndex)
                Cpp.AppendLine($"    Collect(DelegateOps_{DelegateIndex}::Register(Registry));");
            foreach (var Descriptor in Descriptors)
                Cpp.Append(GenerateDescriptorRegistration(Descriptor));
            foreach (var Group in NamespaceValues)
            {
                Cpp.AppendLine("    {");
                Cpp.AppendLine("        AgentEngine::TypeInfo NamespaceInfo{};");
                Cpp.AppendLine($"        NamespaceInfo.Name = {Literal(Group.Key)};");
                Cpp.AppendLine("        NamespaceInfo.Kind = AgentEngine::TypeKind::Struct;");
                foreach (var Value in Group)
                {
                    Cpp.AppendLine($"        NamespaceInfo.Properties.push_back(AgentEngine::BindProperty<int, &::{Value.NativePath}, {Bool(Value.ReadOnly)}>(" +
                        $"{Literal(Value.NativeName)}, {Literal(Value.Type.NativeType)}));");
                }
                Cpp.AppendLine("        Collect(Registry.Types().Add(std::move(NamespaceInfo)));");
                Cpp.AppendLine("    }");
            }

            for (int TypeIndex = 0; TypeIndex < Data.Types.Length; ++TypeIndex)
                Cpp.AppendLine(GenerateTypeRegistration(Module, Data.Types[TypeIndex], TypeIndex));
            foreach (var Function in Functions)
                Cpp.AppendLine(GenerateFunctionRegistration(Function));
            foreach (var Value in Data.StaticValues.Where(Value => Value.OwnerTSPath != null || Value.Constant))
                Cpp.AppendLine(GenerateStaticValueRegistration(Value));
            Cpp.AppendLine("    if (!Errors.empty())");
            Cpp.AppendLine("    {");
            Cpp.AppendLine("        std::string Message = \"TypeScript registration failed: \";");
            Cpp.AppendLine("        for (std::size_t Index = 0; Index < Errors.size(); ++Index)");
            Cpp.AppendLine("        {");
            Cpp.AppendLine("            if (Index != 0) Message += \"; \";");
            Cpp.AppendLine("            Message += Errors[Index];");
            Cpp.AppendLine("        }");
            Cpp.AppendLine("        return std::unexpected(std::move(Message));");
            Cpp.AppendLine("    }");
            Cpp.AppendLine("    return {};");
            Cpp.AppendLine("}");

            return Cpp.ToString();
        }

        private static List<FSTSFunction>? GenerateAccessorFunctions(FSTypeScriptModule Data, StringBuilder Cpp)
        {
            var Result = new List<FSTSFunction>();
            var Names = Data.Types.Select(Type => Type.TSPath)
                .Concat(Data.Functions.Select(Function => Function.TSPath))
                .Concat(Data.StaticValues.Select(Value => Value.TSPath)).ToHashSet(StringComparer.Ordinal);
            int Index = 0;
            foreach (var Value in Data.StaticValues.Where(Value => Value.OwnerTSPath == null && !Value.Constant))
            {
                int Dot = Value.TSPath.LastIndexOf('.');
                string Prefix = Dot < 0 ? "" : Value.TSPath[..Dot];
                string GetterName = "Get" + char.ToUpperInvariant(Value.Name[0]) + Value.Name[1..];
                string GetterPath = CombinePath(Prefix, GetterName);
                if (!Names.Add(GetterPath))
                    return null;
                string Storage = Value.Type.Kind == FTSTypeKind.Class ? Value.Type.NativeType : Value.Type.ValueType;
                string Wrapper = $"GetAgentTSValue{Index}";
                Cpp.AppendLine($"static {Storage} {Wrapper}() {{ return ::{Value.NativePath}; }}");
                var GetterType = Value.Type with { NativeType = Storage };
                Result.Add(new(Wrapper, GetterName, GetterPath, "", GetterType, [], 0, [], false, null,
                    Value.Description, Value.Origin));
                if (!Value.ReadOnly)
                {
                    string SetterName = "Set" + char.ToUpperInvariant(Value.Name[0]) + Value.Name[1..];
                    string SetterPath = CombinePath(Prefix, SetterName);
                    if (!Names.Add(SetterPath))
                        return null;
                    string SetterWrapper = $"SetAgentTSValue{Index}";
                    Cpp.AppendLine($"static void {SetterWrapper}({Storage} Value) {{ ::{Value.NativePath} = Value; }}");
                    var VoidType = new FSType(FTSTypeKind.Void, "void", "void", "void", false, false, false, 0);
                    Result.Add(new(SetterWrapper, SetterName, SetterPath, "", VoidType,
                        [new("value", Value.Type, false)], 0, [], false, null, Value.Description, Value.Origin));
                }
                ++Index;
            }
            if (Result.Count > 0)
                Cpp.AppendLine();
            return Result;
        }

        private static string SuppliedCheck(int Required, int Total) =>
            Required == 0 ? $"Supplied > {Total}" : $"Supplied < {Required} || Supplied > {Total}";

        private static string ActualReturn(FSType Type) => Type.Expected
            ? $"std::expected<{Type.NativeType}, std::string>" : Type.NativeType;

        private static string FunctionPointer(FSTSFunction Function) =>
            $"{ActualReturn(Function.ReturnType)} (*)({string.Join(", ", Function.Parameters.Select(Parameter => Parameter.Type.NativeType))})";

        private static string DelegateCallbackLambda(FDelegateModel Delegate, string CallbackName)
        {
            var Parameters = Delegate.Parameters.Select(Parameter =>
                $"{CppType(Parameter.Type.NativeType)} {Parameter.Name}");
            var Boxes = Delegate.Parameters.Select(Parameter =>
                $"TSNormalize<{Bool(Parameter.Type.Kind == FTSTypeKind.Class && Parameter.Type.IsReference)}>({Parameter.Name})");
            var Body = new StringBuilder();
            Body.Append($"[{CallbackName}]({string.Join(", ", Parameters)})");
            if (Delegate.ReturnType.Kind != FTSTypeKind.Void || Delegate.ReturnType.Expected)
                Body.Append($" -> {ActualReturn(Delegate.ReturnType)}");
            Body.Append(" { ");
            Body.Append($"std::array<std::any, {Delegate.Parameters.Length}> Boxed{{{string.Join(", ", Boxes)}}}; ");
            if (Delegate.ReturnType.Kind == FTSTypeKind.Void)
            {
                Body.Append($"{CallbackName}->Invoke(std::span<const std::any>(Boxed.data(), Boxed.size())); ");
                if (Delegate.ReturnType.Expected)
                    Body.Append("return {}; ");
            }
            else
            {
                Body.Append($"std::any Result = {CallbackName}->Invoke(std::span<const std::any>(Boxed.data(), Boxed.size())); ");
                if (Delegate.ReturnType.Expected)
                    Body.Append($"return std::expected<{Delegate.ReturnType.NativeType}, std::string>(TSDelegateUnbox<{Delegate.ReturnType.NativeType}>(Result)); ");
                else
                    Body.Append($"return TSDelegateUnbox<{Delegate.ReturnType.NativeType}>(Result); ");
            }
            Body.Append("}");
            return Body.ToString();
        }

        private static string GenerateDelegateArgument(FSType Type, int Index, string Name, StringBuilder Output,
            string Indent)
        {
            if (Type.Kind != FTSTypeKind.Class)
            {
                Output.AppendLine($"{Indent}auto Arg{Index} = TSArgument<{Type.NativeType}>(Args, {Index});");
                return $"Arg{Index}";
            }
            string Native = CppNamed(Type.ValueType);
            Output.AppendLine($"{Indent}const auto& Handle{Index} = TSObjectArgument<{Native}>(Args, {Index}, {Bool(!Type.ReadOnly)}, {Literal(Name)});");
            string Pointer = Type.ReadOnly
                ? $"static_cast<const {Native}*>(Handle{Index}.Pointer)"
                : $"static_cast<{Native}*>(const_cast<void*>(Handle{Index}.Pointer))";
            if (Type.IsReference)
            {
                Output.AppendLine($"{Indent}if (!{Pointer}) throw AgentEngine::Interop::Error(\"INVALID_VALUE\", std::string(\"Null object reference: \") + {Literal(Name)});");
                return $"*{Pointer}";
            }
            return Pointer;
        }

        private static string GenerateDelegateOps(FDelegateModel Delegate, int Index)
        {
            var Result = new StringBuilder();
            string Alias = CppNamed(Delegate.AliasType);
            Result.AppendLine($"struct DelegateOps_{Index}");
            Result.AppendLine("{");
            Result.AppendLine($"    using Delegate = {Alias};");
            Result.AppendLine("    using State = Delegate::State;");
            Result.AppendLine("    static std::shared_ptr<void> CreateState() { return std::make_shared<State>(); }");
            Result.AppendLine("    static std::any MakeNative(std::shared_ptr<void> InState)");
            Result.AppendLine("    {");
            Result.AppendLine("        auto Source = std::static_pointer_cast<State>(InState);");
            Result.AppendLine("        return std::any(Delegate(Source ? Source->Clone() : std::make_shared<State>()));");
            Result.AppendLine("    }");
            Result.AppendLine("    static bool IsAlive(const void* InState)");
            Result.AppendLine("    {");
            Result.AppendLine("        return static_cast<const State*>(InState)->Alive.load(std::memory_order_acquire);");
            Result.AppendLine("    }");
            Result.AppendLine("    static bool IsBound(const void* InState)");
            Result.AppendLine("    {");
            Result.AppendLine("        return static_cast<const State*>(InState)->IsBound();");
            Result.AppendLine("    }");
            if (Delegate.Multicast)
            {
                Result.AppendLine("    static AgentEngine::FDelegateHandle Add(void* InState, TI::DelegateCallbackPtr Callback)");
                Result.AppendLine("    {");
                Result.AppendLine("        auto* Value = static_cast<State*>(InState);");
                Result.AppendLine($"        return Value->Add({DelegateCallbackLambda(Delegate, "Callback")});");
                Result.AppendLine("    }");
                Result.AppendLine("    static bool Remove(void* InState, AgentEngine::FDelegateHandle Handle)");
                Result.AppendLine("    {");
                Result.AppendLine("        return static_cast<State*>(InState)->Remove(std::move(Handle));");
                Result.AppendLine("    }");
                Result.AppendLine("    static void Clear(void* InState)");
                Result.AppendLine("    {");
                Result.AppendLine("        static_cast<State*>(InState)->Clear();");
                Result.AppendLine("    }");
                Result.AppendLine("    static void Broadcast(void* InState, std::span<const std::any> Args)");
                Result.AppendLine("    {");
                Result.AppendLine("        auto* Value = static_cast<State*>(InState);");
                var Arguments = new List<string>();
                for (int ParameterIndex = 0; ParameterIndex < Delegate.Parameters.Length; ++ParameterIndex)
                {
                    var Parameter = Delegate.Parameters[ParameterIndex];
                    Arguments.Add(GenerateDelegateArgument(Parameter.Type, ParameterIndex, Parameter.Name, Result, "        "));
                }
                Result.AppendLine($"        Value->Broadcast({string.Join(", ", Arguments)});");
                Result.AppendLine("    }");
            }
            else
            {
                Result.AppendLine("    static bool Bind(void* InState, TI::DelegateCallbackPtr Callback)");
                Result.AppendLine("    {");
                Result.AppendLine("        auto* Value = static_cast<State*>(InState);");
                Result.AppendLine("        if (!Value->Alive.load(std::memory_order_acquire)) return false;");
                Result.AppendLine($"        Value->Bind({DelegateCallbackLambda(Delegate, "Callback")});");
                Result.AppendLine("        return true;");
                Result.AppendLine("    }");
                Result.AppendLine("    static void Unbind(void* InState)");
                Result.AppendLine("    {");
                Result.AppendLine("        static_cast<State*>(InState)->Unbind();");
                Result.AppendLine("    }");
                Result.AppendLine("    static std::any Invoke(void* InState, std::span<const std::any> Args)");
                Result.AppendLine("    {");
                Result.AppendLine("        auto* Value = static_cast<State*>(InState);");
                var Arguments = new List<string>();
                for (int ParameterIndex = 0; ParameterIndex < Delegate.Parameters.Length; ++ParameterIndex)
                {
                    var Parameter = Delegate.Parameters[ParameterIndex];
                    Arguments.Add(GenerateDelegateArgument(Parameter.Type, ParameterIndex, Parameter.Name, Result, "        "));
                }
                bool bClassReference = Delegate.ReturnType.Kind == FTSTypeKind.Class && Delegate.ReturnType.IsReference;
                Result.AppendLine($"        return TSInvoke<{Bool(bClassReference)}>([&]() -> decltype(auto) {{ return Value->Execute({string.Join(", ", Arguments)}); }});");
                Result.AppendLine("    }");
            }
            Result.AppendLine("    static AgentEngine::RegistrationResult Register(TI::Registry& Registry)");
            Result.AppendLine("    {");
            Result.AppendLine("        TI::DelegateDescriptor Entry;");
            Result.AppendLine($"        Entry.Name = {Literal(Delegate.TSPath)};");
            Result.AppendLine($"        Entry.NativeName = {Literal(Delegate.NativeName)};");
            Result.AppendLine($"        Entry.NativeType = typeid({Alias});");
            Result.AppendLine($"        Entry.Multicast = {Bool(Delegate.Multicast)};");
            Result.AppendLine($"        Entry.EventOnly = {Bool(Delegate.EventOnly)};");
            Result.AppendLine($"        Entry.ThreadSafe = {Bool(Delegate.ThreadSafe)};");
            Result.AppendLine("        Entry.CreateState = &CreateState;");
            Result.AppendLine("        Entry.MakeNative = &MakeNative;");
            Result.AppendLine("        Entry.IsAlive = &IsAlive;");
            Result.AppendLine("        Entry.IsBound = &IsBound;");
            if (Delegate.Multicast)
            {
                Result.AppendLine("        Entry.Add = &Add;");
                Result.AppendLine("        Entry.Remove = &Remove;");
                Result.AppendLine("        Entry.Clear = &Clear;");
                Result.AppendLine("        Entry.Broadcast = &Broadcast;");
            }
            else
            {
                Result.AppendLine("        Entry.Bind = &Bind;");
                Result.AppendLine("        Entry.Unbind = &Unbind;");
                Result.AppendLine("        Entry.Invoke = &Invoke;");
            }
            Result.AppendLine($"        Entry.ParameterTypes = {{{string.Join(", ", Delegate.Parameters.Select(Parameter => TypeIndex(Parameter.Type)))}}};");
            Result.AppendLine($"        Entry.ParameterNames = {{{string.Join(", ", Delegate.Parameters.Select(Parameter => Literal(Parameter.Name)))}}};");
            Result.AppendLine($"        Entry.ReturnType = {TypeIndex(Delegate.ReturnType)};");
            Result.AppendLine("        return Registry.AddDelegate(std::move(Entry));");
            Result.AppendLine("    }");
            Result.AppendLine("};");
            return Result.ToString();
        }

        private static string GenerateFunctionRegistration(FSTSFunction Function)
        {
            var Result = new StringBuilder();
            Result.AppendLine("    {");
            Result.AppendLine($"        auto Entry = {(Function.Async ? "TI::AsyncFunction" : "TI::Function")}{{}};");
            Result.AppendLine($"        Entry.Name = {Literal(Function.TSPath)};");
            if (Function.StaticMethod)
                Result.AppendLine($"        Entry.OwnerType = {Literal(Function.OwnerTSPath ?? "")};");
            Result.AppendLine($"        Entry.Parameters = {{{string.Join(", ", Function.Parameters.Select(Parameter => TypeIndex(Parameter.Type)))}}};");
            Result.AppendLine($"        Entry.ParameterNames = {{{string.Join(", ", Function.Parameters.Select(Parameter => Literal(Parameter.Name)))}}};");
            Result.AppendLine($"        Entry.RequiredArguments = {(Function.Defaults > 0 ? Function.Parameters.Length - Function.Defaults : "TI::Function::FullArguments")};");
            Result.AppendLine("        Entry.Invoke = [](std::span<const std::any> Args) -> std::any");
            Result.AppendLine("        {");
            int Required = Function.Parameters.Length - Function.Defaults;
            Result.AppendLine("            std::size_t Supplied = 0;");
            Result.AppendLine("            while (Supplied < Args.size() && Args[Supplied].has_value()) ++Supplied;");
            Result.AppendLine($"            if ({SuppliedCheck(Required, Function.Parameters.Length)})");
            Result.AppendLine("                throw std::runtime_error(\"TypeScript argument count mismatch\");");
            for (int Count = Function.Parameters.Length; Count >= Required; --Count)
            {
                Result.AppendLine($"            if (Supplied == {Count})");
                Result.AppendLine("            {");
                var Arguments = new List<string>();
                for (int Index = 0; Index < Count; ++Index)
                {
                    var Parameter = Function.Parameters[Index];
                    if (Parameter.Type.Kind == FTSTypeKind.Class)
                        Arguments.Add(GenerateFunctionObjectArgument(Parameter.Type, Index, Parameter.Name, Result, "                "));
                    else
                    {
                        Result.AppendLine($"                auto Value{Index} = TSArgument<{Parameter.Type.NativeType}>(Args, {Index});");
                        Arguments.Add($"Value{Index}");
                    }
                }
                string Target = Function.StaticMethod ? $"static_cast<{FunctionPointer(Function)}>(&::{Function.NativeName})" :
                    $"static_cast<{FunctionPointer(Function)}>(&::{Function.NativeName})";
                var CallArguments = Arguments.ToList();
                if (Count < Function.Parameters.Length)
                    CallArguments.AddRange(Function.DefaultValues.TakeLast(Function.Parameters.Length - Count));
                string Call = $"{Target}({string.Join(", ", CallArguments)})";
                bool bClassReference = Function.ReturnType.Kind == FTSTypeKind.Class && Function.ReturnType.IsReference;
                Result.AppendLine($"                return TSInvoke<{Bool(bClassReference)}>([&]() -> decltype(auto) {{ return {Call}; }});");
                Result.AppendLine("            }");
            }
            Result.AppendLine("            throw std::runtime_error(\"TypeScript argument count mismatch\");");
            Result.AppendLine("        };");
            Result.AppendLine($"        Collect(Registry.{(Function.Async ? "AddAsyncFunction" : "AddFunction")}(std::move(Entry)));");
            Result.AppendLine("    }");
            return Result.ToString();
        }

        private static string GenerateFunctionObjectArgument(FSType Type, int Index, string Name, StringBuilder Output, string Indent)
        {
            string Native = CppNamed(Type.ValueType);
            Output.AppendLine($"{Indent}const auto& Handle{Index} = TSObjectArgument<{Native}>(Args, {Index}, {Bool(!Type.ReadOnly)}, {Literal(Name)});");
            string Pointer = Type.ReadOnly
                ? $"static_cast<const {Native}*>(Handle{Index}.Pointer)"
                : $"static_cast<{Native}*>(const_cast<void*>(Handle{Index}.Pointer))";
            if (Type.IsReference)
            {
                Output.AppendLine($"{Indent}if (!{Pointer}) throw AgentEngine::Interop::Error(\"INVALID_VALUE\", std::string(\"Null object reference: \") + {Literal(Name)});");
                return Type.ReadOnly ? $"*{Pointer}" : $"*{Pointer}";
            }
            return Pointer;
        }

        private static void GenerateProxyClasses(FSTypeScriptModule Data, StringBuilder Cpp)
        {
            for (int TypeIndex = 0; TypeIndex < Data.Types.Length; ++TypeIndex)
            {
                var Type = Data.Types[TypeIndex];
                if (!Type.Subclassable)
                    continue;
                string Proxy = ProxyName(Type, TypeIndex);
                string Base = CppQualified(Type.NativeName);
                Cpp.AppendLine($"class {Proxy} : public {Base}");
                Cpp.AppendLine("{");
                Cpp.AppendLine("public:");
                Cpp.AppendLine("    std::shared_ptr<TI::ProxyState> State;");
                foreach (var Constructor in Type.Constructors)
                {
                    var Parameters = Constructor.Parameters
                        .Select((Parameter, Index) => $"{CppType(Parameter.Type.NativeType)} TSParam{Index}")
                        .ToList();
                    string Signature = "std::shared_ptr<TI::ProxyState> TSState" +
                        (Parameters.Count == 0 ? "" : ", " + string.Join(", ", Parameters));
                    string Arguments = string.Join(", ", Enumerable.Range(0, Constructor.Parameters.Length)
                        .Select(Index => $"TSParam{Index}"));
                    Cpp.AppendLine($"    {Proxy}({Signature})");
                    Cpp.AppendLine($"        : {Base}({Arguments}), State(std::move(TSState)) {{}}");
                }
                foreach (var Method in Type.Methods.Where(Method => Method.Override))
                    GenerateProxyOverride(Type, Method, Cpp);
                for (int Index = 0; Index < Type.Methods.Length; ++Index)
                {
                    var Method = Type.Methods[Index];
                    if (Method.PureVirtual || Method.Static)
                        continue;
                    string OwnerType = CppQualified(Type.NativeName);
                    string SelfExpression = Method.Const
                        ? $"static_cast<const {Proxy}*>(static_cast<const {OwnerType}*>(Handle.Pointer))"
                        : $"static_cast<{Proxy}*>(static_cast<{OwnerType}*>(const_cast<void*>(Handle.Pointer)))";
                    Cpp.AppendLine($"    static std::any InvokeBase{Index}(const TI::Registry& Registry, const TI::NativeObject& Handle, std::span<const std::any> Args)");
                    Cpp.AppendLine("    {");
                    Cpp.AppendLine("        (void)Registry;");
                    Cpp.Append(GenerateBaseInvocationBody(Type, Method, "        ", Proxy, SelfExpression));
                    Cpp.AppendLine("    }");
                }
                Cpp.AppendLine("};");
                Cpp.AppendLine();
            }
        }

        private static void GenerateProxyOverride(FSTSType Owner, FSTSMethod Method, StringBuilder Cpp)
        {
            var Parameters = Method.Parameters
                .Select((Parameter, Index) => $"{CppType(Parameter.Type.NativeType)} TSParam{Index}")
                .ToList();
            string ReturnNative = CppType(Method.ReturnType.NativeType);
            string Qualifiers = (Method.Const ? " const" : "") + (Method.LValueQualified ? " &" : "");
            Cpp.AppendLine($"    {ReturnNative} {Method.NativeName}({string.Join(", ", Parameters)}){Qualifiers} override");
            Cpp.AppendLine("    {");
            int Count = Method.Parameters.Length;
            if (Count == 0)
                Cpp.AppendLine("        std::array<std::any, 0> TSArgs{};");
            else
            {
                var Values = new List<string>();
                for (int Index = 0; Index < Count; ++Index)
                {
                    var Parameter = Method.Parameters[Index];
                    if (Parameter.Type.Kind == FTSTypeKind.Class)
                    {
                        Values.Add(Parameter.Type.IsPointer
                            ? $"std::any(TI::Borrow(TSParam{Index}, {Bool(Parameter.Type.ReadOnly)}))"
                            : $"std::any(TI::Borrow(&TSParam{Index}, {Bool(Parameter.Type.ReadOnly)}))");
                    }
                    else
                        Values.Add($"std::any(TSParam{Index})");
                }
                Cpp.AppendLine($"        std::array<std::any, {Count}> TSArgs{{{string.Join(", ", Values)}}};");
            }
            Cpp.AppendLine("        bool TSCalled = false;");
            Cpp.AppendLine($"        std::any TSResult = this->State->Invoke({Literal(Method.Name)}, TSArgs, &TSCalled);");
            Cpp.AppendLine("        if (!TSCalled)");
            Cpp.AppendLine("        {");
            if (Method.PureVirtual)
                Cpp.AppendLine($"            throw TI::Error(\"INVALID_VALUE\", {Literal("Pure virtual method '" + Method.Name + "' must be implemented by the TypeScript subclass")});");
            else
            {
                string BaseCall = $"{CppQualified(Owner.NativeName)}::{Method.NativeName}(" +
                    string.Join(", ", Enumerable.Range(0, Method.Parameters.Length).Select(Index => $"TSParam{Index}")) + ")";
                if (Method.ReturnType.Kind == FTSTypeKind.Void)
                {
                    Cpp.AppendLine($"            {BaseCall};");
                    Cpp.AppendLine("            return;");
                }
                else
                    Cpp.AppendLine($"            return {BaseCall};");
            }
            Cpp.AppendLine("        }");
            var Return = Method.ReturnType;
            if (Return.Kind == FTSTypeKind.Void)
            {
                Cpp.AppendLine("        (void)TSResult;");
                Cpp.AppendLine("        return;");
            }
            else if (Return.Kind == FTSTypeKind.Class && !Return.UniquePtr)
            {
                string Pointee = CppNamed(Return.ValueType);
                Cpp.AppendLine("        auto* TSHandle = std::any_cast<TI::NativeObject>(&TSResult);");
                Cpp.AppendLine($"        if (!TSHandle) throw TI::Error(\"INVALID_VALUE\", {Literal("Override return type mismatch for '" + Method.Name + "'")});");
                if (Return.IsPointer)
                {
                    Cpp.AppendLine("        if (!TSHandle->Pointer) return nullptr;");
                    Cpp.AppendLine($"        if (TSHandle->Type != typeid({Pointee})) throw TI::Error(\"INVALID_VALUE\", {Literal("Override return object type mismatch for '" + Method.Name + "'")});");
                    if (!Return.ReadOnly)
                        Cpp.AppendLine($"        if (TSHandle->ReadOnly) throw TI::Error(\"INVALID_VALUE\", {Literal("Override returned a read-only object for '" + Method.Name + "'")});");
                    Cpp.AppendLine($"        return static_cast<{ReturnNative}>(const_cast<void*>(TSHandle->Pointer));");
                }
                else if (Return.IsReference)
                {
                    Cpp.AppendLine($"        if (!TSHandle->Pointer) throw TI::Error(\"INVALID_VALUE\", {Literal("Override returned null for reference '" + Method.Name + "'")});");
                    Cpp.AppendLine($"        if (TSHandle->Type != typeid({Pointee})) throw TI::Error(\"INVALID_VALUE\", {Literal("Override return object type mismatch for '" + Method.Name + "'")});");
                    if (!Return.ReadOnly)
                        Cpp.AppendLine($"        if (TSHandle->ReadOnly) throw TI::Error(\"INVALID_VALUE\", {Literal("Override returned a read-only object for '" + Method.Name + "'")});");
                    string Const = Return.ReadOnly ? "const " : "";
                    Cpp.AppendLine($"        return *static_cast<{Const}{Pointee}*>(const_cast<void*>(TSHandle->Pointer));");
                }
                else
                    Cpp.AppendLine($"        throw TI::Error(\"INVALID_VALUE\", {Literal("Unsupported class return for '" + Method.Name + "'")});");
            }
            else
            {
                string ValueType = CppNamed(Return.ValueType);
                Cpp.AppendLine($"        auto* TSValue = std::any_cast<{ValueType}>(&TSResult);");
                Cpp.AppendLine($"        if (!TSValue) throw TI::Error(\"INVALID_VALUE\", {Literal("Override return type mismatch for '" + Method.Name + "'")});");
                Cpp.AppendLine("        return *TSValue;");
            }
            Cpp.AppendLine("    }");
        }

        private static string GenerateBaseInvocationBody(FSTSType Owner, FSTSMethod Method, string Indent,
            string SelfType, string SelfExpression)
        {
            var Result = new StringBuilder();
            Result.AppendLine($"{Indent}if (!Handle.Pointer) throw std::runtime_error(\"Null native object\");");
            if (!Method.Const)
                Result.AppendLine($"{Indent}if (Handle.ReadOnly) throw std::runtime_error(\"Native object is read-only\");");
            string OwnerType = CppNamed(Owner.NativeName);
            if (Method.Const)
                Result.AppendLine($"{Indent}const {SelfType}* Self = {SelfExpression};");
            else
                Result.AppendLine($"{Indent}{SelfType}* Self = {SelfExpression};");
            int Total = Method.Parameters.Length;
            int Required = Total - Method.Defaults;
            Result.AppendLine($"{Indent}std::size_t Supplied = 0;");
            Result.AppendLine($"{Indent}while (Supplied < Args.size() && Args[Supplied].has_value()) ++Supplied;");
            Result.AppendLine($"{Indent}if ({SuppliedCheck(Required, Total)}) throw std::runtime_error(\"TypeScript argument count mismatch\");");
            for (int Count = Total; Count >= Required; --Count)
            {
                Result.AppendLine($"{Indent}if (Supplied == {Count})");
                Result.AppendLine($"{Indent}{{");
                var Arguments = new List<string>();
                for (int Index = 0; Index < Count; ++Index)
                {
                    var Parameter = Method.Parameters[Index];
                    if (Parameter.Type.Kind == FTSTypeKind.Class)
                        Arguments.Add(GenerateFunctionObjectArgument(Parameter.Type, Index, Parameter.Name, Result, Indent + "    "));
                    else
                    {
                        Result.AppendLine($"{Indent}    auto TSValue{Index} = TSArgument<{Parameter.Type.NativeType}>(Args, {Index});");
                        Arguments.Add(Parameter.Type.IsReference && Parameter.Type.ReadOnly
                            ? $"std::as_const(TSValue{Index})" : $"TSValue{Index}");
                    }
                }
                if (Count < Total)
                    Arguments.AddRange(Method.DefaultValues.TakeLast(Total - Count));
                string Call = $"Self->{CppQualified(Owner.NativeName)}::{Method.NativeName}({string.Join(", ", Arguments)})";
                bool bClassReference = Method.ReturnType.Kind == FTSTypeKind.Class && Method.ReturnType.IsReference;
                Result.AppendLine($"{Indent}    return TSInvoke<{Bool(bClassReference)}>([&]() -> decltype(auto) {{ return {Call}; }});");
                Result.AppendLine($"{Indent}}}");
            }
            Result.AppendLine($"{Indent}throw std::runtime_error(\"TypeScript argument count mismatch\");");
            return Result.ToString();
        }

        private static string GenerateBaseInvocationLambda(FSTSType Owner, FSTSMethod Method, string Indent,
            string? Proxy = null, int MethodIndex = -1)
        {
            var Result = new StringBuilder();
            if (Method.PureVirtual)
            {
                Result.AppendLine($"{Indent}[](const TI::Registry&, const TI::NativeObject&, std::span<const std::any>) -> std::any");
                Result.AppendLine($"{Indent}{{");
                Result.AppendLine($"{Indent}    throw TI::Error(\"INVALID_VALUE\", {Literal("Pure virtual method '" + Method.Name + "' has no base implementation")});");
                Result.AppendLine($"{Indent}}},");
                return Result.ToString();
            }
            Result.AppendLine($"{Indent}[](const TI::Registry& Registry, const TI::NativeObject& Handle, std::span<const std::any> Args) -> std::any");
            Result.AppendLine($"{Indent}{{");
            if (Proxy != null)
            {
                Result.AppendLine($"{Indent}    (void)Registry;");
                Result.AppendLine($"{Indent}    return {Proxy}::InvokeBase{MethodIndex}(Registry, Handle, Args);");
                Result.AppendLine($"{Indent}}},");
                return Result.ToString();
            }
            string OwnerType = CppNamed(Owner.NativeName);
            string SelfExpression = Method.Const
                ? $"static_cast<const {OwnerType}*>(Handle.Pointer)"
                : $"static_cast<{OwnerType}*>(const_cast<void*>(Handle.Pointer))";
            Result.Append(GenerateBaseInvocationBody(Owner, Method, Indent + "    ", OwnerType, SelfExpression));
            Result.AppendLine($"{Indent}}},");
            return Result.ToString();
        }

        private static string GenerateCreateProxy(FSTSType Type, int TypeIndex, string Module, string Indent)
        {
            var Result = new StringBuilder();
            string Proxy = ProxyName(Type, TypeIndex);
            string Owner = CppQualified(Type.NativeName);
            string AdoptProxy = CppReflectionEmitter.TypeScriptAdoptProxyName(Module, TypeIndex);
            Result.AppendLine($"{Indent}Entry.CreateProxy = [](const TI::Registry&, std::span<const std::any> Args, std::string_view Signature, std::shared_ptr<TI::ProxyState> State) -> AgentEngine::CreationResult");
            Result.AppendLine($"{Indent}{{");
            foreach (var Constructor in Type.Constructors)
            {
                int Total = Constructor.Parameters.Length;
                int Required = Total - Constructor.Defaults;
                Result.AppendLine($"{Indent}    if (Signature == {Literal(Constructor.Signature)})");
                Result.AppendLine($"{Indent}    {{");
                Result.AppendLine($"{Indent}        std::size_t Supplied = Args.size();");
                Result.AppendLine($"{Indent}        while (Supplied > 0 && !Args[Supplied - 1].has_value()) --Supplied;");
                Result.AppendLine($"{Indent}        if ({SuppliedCheck(Required, Total)})");
                Result.AppendLine($"{Indent}            return std::unexpected(AgentEngine::ReflectionError::ArgumentCount);");
                for (int Count = Total; Count >= Required; --Count)
                {
                    Result.AppendLine($"{Indent}        if (Supplied == {Count})");
                    Result.AppendLine($"{Indent}        {{");
                    var Arguments = new List<string>();
                    for (int Index = 0; Index < Count; ++Index)
                    {
                        var Parameter = Constructor.Parameters[Index];
                        if (Parameter.Type.Kind == FTSTypeKind.Class)
                            Arguments.Add(GenerateFunctionObjectArgument(Parameter.Type, Index, Parameter.Name, Result, Indent + "            "));
                        else
                        {
                            Result.AppendLine($"{Indent}            auto TSValue{Index} = TSArgument<{Parameter.Type.NativeType}>(Args, {Index});");
                            Arguments.Add(Parameter.Type.IsReference && Parameter.Type.ReadOnly
                                ? $"std::as_const(TSValue{Index})" : $"TSValue{Index}");
                        }
                    }
                    if (Count < Total)
                        Arguments.AddRange(Constructor.DefaultValues.TakeLast(Total - Count));
                    Result.AppendLine($"{Indent}            auto TSCreated = std::make_unique<{Proxy}>(std::move(State)" +
                        (Arguments.Count == 0 ? "" : ", " + string.Join(", ", Arguments)) + ");");
                    Result.AppendLine($"{Indent}            auto* TSRaw = TSCreated.release();");
                    Result.AppendLine($"{Indent}            return {AdoptProxy}(static_cast<{Owner}*>(TSRaw), [](void* TSPointer) {{ delete static_cast<{Proxy}*>(static_cast<{Owner}*>(TSPointer)); }});");
                    Result.AppendLine($"{Indent}        }}");
                }
                Result.AppendLine($"{Indent}        return std::unexpected(AgentEngine::ReflectionError::ArgumentCount);");
                Result.AppendLine($"{Indent}    }}");
            }
            Result.AppendLine($"{Indent}    return std::unexpected(AgentEngine::ReflectionError::TypeMismatch);");
            Result.AppendLine($"{Indent}}};");
            return Result.ToString();
        }

        private static string GenerateTypeRegistration(string Module, FSTSType Type, int TypeIndex)
        {
            var Result = new StringBuilder();
            Result.AppendLine("    {");
            Result.AppendLine("        auto Entry = TI::TypeExport{};");
            Result.AppendLine($"        Entry.Name = {Literal(Type.TSPath)};");
            Result.AppendLine($"        Entry.Kind = AgentEngine::TypeKind::{Type.Kind};");
            Result.AppendLine($"        Entry.Subclassable = {Bool(Type.Subclassable)};");
            Result.AppendLine($"        Entry.Describe = &{CppReflectionEmitter.TypeScriptDescribeName(Module, TypeIndex)};");
            Result.AppendLine($"        Entry.ConstructorSignatures = {{{string.Join(", ", Type.Constructors.Select(Constructor => Literal(Constructor.Signature)))}}};");
            Result.AppendLine($"        Entry.ConstructorPublic = {{{string.Join(", ", Type.Constructors.Select(Constructor => Bool(!Constructor.Protected)))}}};");
            Result.AppendLine($"        Entry.ConstructorParameterNames = {{{string.Join(", ", Type.Constructors.Select(Constructor => "{" + string.Join(", ", Constructor.Parameters.Select(Parameter => Literal(Parameter.Name))) + "}"))}}};");
            foreach (var Property in Type.Properties.Where(Property => !Property.Static))
                Result.AppendLine(GeneratePropertyRegistration(Type, Property, "        "));
            for (int Index = 0; Index < Type.Methods.Length; ++Index)
                Result.AppendLine(GenerateMethodRegistration(Type, Type.Methods[Index], "        ",
                    Type.Subclassable ? ProxyName(Type, TypeIndex) : null, Index));
            if (Type.Kind == "Struct")
            {
                Result.AppendLine("        Entry.Construct = [](std::span<const std::any> Args) -> std::any");
                Result.AppendLine("        {");
                Result.AppendLine($"            static_assert(std::is_aggregate_v<::{Type.NativeName}>, \"TypeScript stage 1 structs must be aggregates\");");
                Result.AppendLine($"            if (Args.size() != {Type.Properties.Count(Property => !Property.Static)}) throw std::runtime_error(\"Struct argument count mismatch\");");
                var Fields = new List<string>();
                var InstanceProperties = Type.Properties.Where(Property => !Property.Static).ToArray();
                for (int Index = 0; Index < InstanceProperties.Length; ++Index)
                {
                    var Property = InstanceProperties[Index];
                    string Value;
                    if (Property.Type.Kind == FTSTypeKind.Class && Property.Type.IsReference)
                    {
                        string Native = CppNamed(Property.Type.ValueType);
                        string HandleName = $"FieldHandle{Index}";
                        string PointerName = $"FieldPointer{Index}";
                        Result.AppendLine($"            const auto& {HandleName} = TSObjectArgument<{Native}>(std::span<const std::any>(&Args[{Index}], 1), 0, {Bool(!Property.Type.ReadOnly)}, {Literal(Property.NativeName)});");
                        string Pointer = Property.Type.ReadOnly ? $"static_cast<const {Native}*>({HandleName}.Pointer)" :
                            $"static_cast<{Native}*>(const_cast<void*>({HandleName}.Pointer))";
                        Result.AppendLine($"            auto* {PointerName} = {Pointer};");
                        Result.AppendLine($"            if (!{PointerName}) throw AgentEngine::Interop::Error(\"INVALID_VALUE\", std::string(\"Null object reference: \") + {Literal(Property.NativeName)});");
                        Value = $"*{PointerName}";
                    }
                    else if (Property.Type.Kind == FTSTypeKind.Class)
                    {
                        string Temporary = $"Field{Index}";
                        Result.AppendLine($"            std::any {Temporary} = Args[{Index}];");
                        Result.Append(GenerateObjectConversion(Property.Type, $"Args[{Index}]", Temporary, "            ", Property.NativeName));
                        Value = $"std::any_cast<AgentEngine::Detail::Stored<{Property.Type.NativeType}>>({Temporary})";
                    }
                    else
                        Value = $"TSArgument<{Property.Type.NativeType}>(Args, {Index})";
                    Fields.Add($".{Property.NativeName} = {Value}");
                }
                Result.AppendLine($"            return std::any(::{Type.NativeName}{{{string.Join(", ", Fields)}}});");
                Result.AppendLine("        };");
            }
            else if (Type.Kind == "Class")
            {
                Result.AppendLine($"        Entry.Handle = [](const AgentEngine::DynamicObject& Object) -> TI::NativeObject");
                Result.AppendLine("        {");
                Result.AppendLine($"            auto* Pointer = Object.Get<::{Type.NativeName}>();");
                Result.AppendLine("            if (!Pointer) throw std::runtime_error(\"Native object type mismatch\");");
                Result.AppendLine("            return TI::Borrow(Pointer, false);");
                Result.AppendLine("        };");
                var ObjectConstructors = Type.Constructors.Where(Constructor => Constructor.Parameters.Any(Parameter => Parameter.Type.Kind == FTSTypeKind.Class)).ToArray();
                if (ObjectConstructors.Length > 0)
                    Result.AppendLine(GenerateCreateObject(Type, "        "));
                if (Type.Subclassable)
                    Result.Append(GenerateCreateProxy(Type, TypeIndex, Module, "        "));
            }
            Result.AppendLine("        Collect(Registry.AddType(std::move(Entry)));");
            Result.AppendLine("    }");
            return Result.ToString();
        }

        private static string GeneratePropertyRegistration(FSTSType Owner, FSTSProperty Property, string Indent)
        {
            var Result = new StringBuilder();
            Result.AppendLine();
            Result.AppendLine($"{Indent}Entry.Properties.push_back({{");
            Result.AppendLine($"{Indent}    {Literal(Property.Name)}, {Literal(Property.NativeName)}, {Bool(Property.ReadOnly)},");
            if (Owner.Kind == "Struct")
            {
                Result.AppendLine($"{Indent}    [](const std::any& Input) -> std::any");
                Result.AppendLine($"{Indent}    {{");
                Result.AppendLine($"{Indent}        auto* Object = std::any_cast<::{Owner.NativeName}>(&Input);");
                Result.AppendLine($"{Indent}        if (!Object) throw std::runtime_error(\"Struct value type mismatch\");");
                string FieldValue = Property.Type.Kind == FTSTypeKind.Class
                    ? $"TSNormalize<{Bool(Property.Type.IsReference)}>(Object->{Property.NativeName})" : $"std::any(Object->{Property.NativeName})";
                Result.AppendLine($"{Indent}        return {FieldValue};");
                Result.AppendLine($"{Indent}    }},");
                Result.AppendLine($"{Indent}    nullptr, nullptr");
            }
            else
            {
                string Native = CppNamed(Owner.NativeName);
                Result.AppendLine($"{Indent}    nullptr,");
                Result.AppendLine($"{Indent}    [](const TI::Registry& Registry, const TI::NativeObject& Handle) -> std::any");
                Result.AppendLine($"{Indent}    {{");
                Result.AppendLine($"{Indent}        if (!Handle.Pointer) throw std::runtime_error(\"Null native object\");");
                Result.AppendLine($"{Indent}        auto Result = Handle.ReadOnly");
                Result.AppendLine($"{Indent}            ? Registry.Types().GetProperty(*static_cast<const {Native}*>(Handle.Pointer), {Literal(Property.NativeName)})");
                Result.AppendLine($"{Indent}            : Registry.Types().GetProperty(*static_cast<{Native}*>(const_cast<void*>(Handle.Pointer)), {Literal(Property.NativeName)});");
                Result.AppendLine($"{Indent}        if (!Result) throw std::runtime_error(std::string(\"Native property '{Property.NativeName}' read failed: \") + TSReflectionError(Result.error()));");
                if (Property.Type.Kind == FTSTypeKind.Delegate)
                {
                    Result.AppendLine($"{Indent}        auto* State = std::any_cast<AgentEngine::FDelegateStateRef>(&Result.value());");
                    Result.AppendLine($"{Indent}        if (!State) throw std::runtime_error(\"Native property '{Property.NativeName}' is not a delegate\");");
                    Result.AppendLine($"{Indent}        return std::any(TI::NativeDelegate{{State->State, State->Type, {Bool(Property.EventOnly)}}});");
                }
                else
                {
                    Result.AppendLine($"{Indent}        return TSNormalizeAny<{ActualReturn(Property.Type)}, {Bool(Property.Type.Kind == FTSTypeKind.Class && Property.Type.IsReference)}>(Result.value());");
                }
                Result.AppendLine($"{Indent}    }},");
                if (Property.ReadOnly)
                    Result.AppendLine($"{Indent}    nullptr");
                else
                {
                    Result.AppendLine($"{Indent}    [](const TI::Registry& Registry, const TI::NativeObject& Handle, const std::any& Input)");
                    Result.AppendLine($"{Indent}    {{");
                    Result.AppendLine($"{Indent}        if (!Handle.Pointer) throw std::runtime_error(\"Null native object\");");
                    Result.AppendLine($"{Indent}        if (Handle.ReadOnly) throw std::runtime_error(\"Native object is read-only\");");
                    Result.AppendLine($"{Indent}        std::any Converted = Input;");
                    if (Property.Type.Kind == FTSTypeKind.Class)
                        Result.Append(GenerateObjectConversion(Property.Type, "Input", "Converted", Indent + "        ", Property.NativeName, bValueReference: true));
                    Result.AppendLine($"{Indent}        auto Result = Registry.Types().SetProperty(*static_cast<{Native}*>(const_cast<void*>(Handle.Pointer)), {Literal(Property.NativeName)}, Converted);");
                    Result.AppendLine($"{Indent}        if (!Result) throw std::runtime_error(std::string(\"Native property '{Property.NativeName}' write failed: \") + TSReflectionError(Result.error()));");
                    Result.AppendLine($"{Indent}    }}");
                }
            }
            Result.AppendLine($"{Indent}}});");
            return Result.ToString();
        }

        private static string GenerateMethodRegistration(FSTSType Owner, FSTSMethod Method, string Indent,
            string? Proxy = null, int MethodIndex = -1)
        {
            var Result = new StringBuilder();
            string Native = CppNamed(Owner.NativeName);
            Result.AppendLine($"{Indent}Entry.Methods.push_back({{{Literal(Method.Name)}, {Literal(Method.NativeName)}, {Literal(Method.Signature)}, nullptr,");
            Result.AppendLine($"{Indent}    [](const TI::Registry& Registry, const TI::NativeObject& Handle, std::span<const std::any> Args) -> std::any");
            Result.AppendLine($"{Indent}    {{");
            Result.AppendLine($"{Indent}        if (!Handle.Pointer) throw std::runtime_error(\"Null native object\");");
            Result.AppendLine($"{Indent}        std::vector<std::any> Converted;");
            Result.AppendLine($"{Indent}        Converted.reserve(Args.size());");
            // 类型相关的对象解包按每个参数展开，避免在运行期丢失 NativeObject 的具体指针类型。
            for (int Index = 0; Index < Method.Parameters.Length; ++Index)
            {
                var Parameter = Method.Parameters[Index];
                Result.AppendLine($"{Indent}        if (Args.size() > {Index})");
                Result.AppendLine($"{Indent}        {{");
                Result.AppendLine($"{Indent}            Converted.push_back(Args[{Index}]);");
                if (Parameter.Type.Kind == FTSTypeKind.Class)
                    Result.Append(GenerateObjectConversion(Parameter.Type, $"Args[{Index}]", $"Converted.back()", Indent + "            ", Method.NativeName + "." + Parameter.Name));
                Result.AppendLine($"{Indent}        }}");
            }
            Result.AppendLine($"{Indent}        auto Result = Handle.ReadOnly");
            Result.AppendLine($"{Indent}            ? Registry.Types().InvokeExact(*static_cast<const {Native}*>(Handle.Pointer), {Literal(Method.NativeName)}, {Literal(Method.Signature)}, Converted)");
            Result.AppendLine($"{Indent}            : Registry.Types().InvokeExact(*static_cast<{Native}*>(const_cast<void*>(Handle.Pointer)), {Literal(Method.NativeName)}, {Literal(Method.Signature)}, Converted);");
            Result.AppendLine($"{Indent}        if (!Result) throw std::runtime_error(std::string(\"Native method '{Method.NativeName}' invocation failed: \") + TSReflectionError(Result.error()));");
            Result.AppendLine($"{Indent}        return TSNormalizeAny<{ActualReturn(Method.ReturnType)}>(Result.value());");
            Result.AppendLine($"{Indent}    }}, {{{string.Join(", ", Method.Parameters.Select(Parameter => Literal(Parameter.Name)))}}}, {Bool(Method.PureVirtual)}, {TypeIndex(Method.ReturnType)},");
            if (Owner.Subclassable && !Method.Static)
                Result.Append(GenerateBaseInvocationLambda(Owner, Method, Indent + "    ", Proxy, MethodIndex));
            else
                Result.AppendLine($"{Indent}    nullptr,");
            Result.AppendLine($"{Indent}    {Bool(Method.Async)}, {Bool(Method.ThreadSafe)}");
            Result.AppendLine($"{Indent}}});");
            return Result.ToString();
        }

        private static string GenerateObjectConversion(FSType Type, string Input, string Output, string Indent, string Context,
            bool bValueReference = false)
        {
            string Native = CppNamed(Type.ValueType);
            var Result = new StringBuilder();
            Result.AppendLine($"{Indent}{{");
            Result.AppendLine($"{Indent}    const auto& Handle = TSObjectArgument<{Native}>(std::span<const std::any>(&{Input}, 1), 0, {Bool(!Type.ReadOnly)}, {Literal(Context)});");
            string Pointer = Type.ReadOnly ? $"static_cast<const {Native}*>(Handle.Pointer)" :
                $"static_cast<{Native}*>(const_cast<void*>(Handle.Pointer))";
            if (Type.IsReference)
            {
                Result.AppendLine($"{Indent}    if (!{Pointer}) throw AgentEngine::Interop::Error(\"INVALID_VALUE\", std::string(\"Null object reference: \") + {Literal(Context)});");
                string ReferenceValue = bValueReference ? $"*{Pointer}" :
                    Type.ReadOnly ? $"std::cref(*{Pointer})" : $"std::ref(*{Pointer})";
                Result.AppendLine($"{Indent}    {Output} = std::any({ReferenceValue});");
            }
            else
                Result.AppendLine($"{Indent}    {Output} = std::any({Pointer});");
            Result.AppendLine($"{Indent}}}");
            return Result.ToString();
        }

        private static string GenerateCreateObject(FSTSType Type, string Indent)
        {
            var Result = new StringBuilder();
            Result.AppendLine($"{Indent}Entry.CreateObject = [](const TI::Registry& Registry, std::span<const std::any> Args, std::string_view Signature) -> AgentEngine::CreationResult");
            Result.AppendLine($"{Indent}{{");
            foreach (var Constructor in Type.Constructors)
            {
                Result.AppendLine($"{Indent}    if (Signature == {Literal(Constructor.Signature)})");
                Result.AppendLine($"{Indent}    {{");
                Result.AppendLine($"{Indent}        std::vector<std::any> Converted;");
                Result.AppendLine($"{Indent}        Converted.reserve(Args.size());");
                for (int Index = 0; Index < Constructor.Parameters.Length; ++Index)
                {
                    var Parameter = Constructor.Parameters[Index];
                    Result.AppendLine($"{Indent}        if (Args.size() > {Index})");
                    Result.AppendLine($"{Indent}        {{");
                    Result.AppendLine($"{Indent}            Converted.push_back(Args[{Index}]);");
                    if (Parameter.Type.Kind == FTSTypeKind.Class)
                        Result.Append(GenerateObjectConversion(Parameter.Type, $"Args[{Index}]", "Converted.back()", Indent + "            ", Constructor.Signature + "." + Parameter.Name));
                    Result.AppendLine($"{Indent}        }}");
                }
                Result.AppendLine($"{Indent}        auto Result = Registry.Types().Create({Literal(Type.NativeName)}, Converted, Signature);");
                Result.AppendLine($"{Indent}        if (!Result) return std::unexpected(Result.error());");
                Result.AppendLine($"{Indent}        return std::move(Result.value());");
                Result.AppendLine($"{Indent}    }}");
            }
            Result.AppendLine($"{Indent}    return std::unexpected(AgentEngine::ReflectionError::TypeMismatch);");
            Result.AppendLine($"{Indent}}};");
            return Result.ToString();
        }

        private static string GenerateStaticValueRegistration(FSTSStaticValue Value)
        {
            var Result = new StringBuilder();
            Result.AppendLine("    {");
            Result.AppendLine("        auto Entry = TI::StaticValue{};");
            Result.AppendLine($"        Entry.Name = {Literal(Value.TSPath)};");
            if (Value.OwnerTSPath != null)
                Result.AppendLine($"        Entry.OwnerType = {Literal(Value.OwnerTSPath)};");
            Result.AppendLine($"        Entry.NativeName = {Literal(Value.NativePath)};");
            Result.AppendLine($"        Entry.Type = {TypeIndex(Value.Type)};");
            Result.AppendLine($"        Entry.ReadOnly = {Bool(Value.ReadOnly)};");
            Result.AppendLine("        Entry.Get = [](const TI::Registry& Registry) -> std::any");
            Result.AppendLine("        {");
            Result.AppendLine($"            auto Result = Registry.Types().GetStaticProperty({Literal(Value.NativeOwner)}, {Literal(Value.NativeName)});");
            Result.AppendLine($"            if (!Result) throw std::runtime_error(std::string(\"Native static value '{Value.NativePath}' read failed: \") + TSReflectionError(Result.error()));");
            if (Value.Type.Kind == FTSTypeKind.Delegate)
            {
                Result.AppendLine("            auto* State = std::any_cast<AgentEngine::FDelegateStateRef>(&Result.value());");
                Result.AppendLine($"            if (!State) throw std::runtime_error(\"Native static value '{Value.NativePath}' is not a delegate\");");
                Result.AppendLine($"            return std::any(TI::NativeDelegate{{State->State, State->Type, {Bool(Value.EventOnly)}}});");
            }
            else
            {
                Result.AppendLine($"            return TSNormalizeAny<{ActualReturn(Value.Type)}, {Bool(Value.Type.Kind == FTSTypeKind.Class && Value.Type.IsReference)}>(Result.value());");
            }
            Result.AppendLine("        };");
            if (!Value.ReadOnly)
            {
                Result.AppendLine("        Entry.Set = [](const TI::Registry& Registry, const std::any& Input)");
                Result.AppendLine("        {");
                Result.AppendLine("            std::any Converted = Input;");
                if (Value.Type.Kind == FTSTypeKind.Class)
                    Result.Append(GenerateObjectConversion(Value.Type, "Input", "Converted", "            ", Value.NativePath, bValueReference: true));
                Result.AppendLine($"            auto Result = Registry.Types().SetStaticProperty({Literal(Value.NativeOwner)}, {Literal(Value.NativeName)}, Converted);");
                Result.AppendLine($"            if (!Result) throw std::runtime_error(std::string(\"Native static value '{Value.NativePath}' write failed: \") + TSReflectionError(Result.error()));");
                Result.AppendLine("        };");
            }
            Result.AppendLine("        Collect(Registry.AddStaticValue(std::move(Entry)));");
            Result.AppendLine("    }");
            return Result.ToString();
        }

    }
}
