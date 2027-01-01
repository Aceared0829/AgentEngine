using System.Text;

namespace AgentEngine.ReflectionCodeGen
{
    internal static partial class TsAdapterEmitter
    {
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
