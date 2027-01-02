using System.Text;

namespace AgentEngine.ReflectionCodeGen
{
    internal static partial class TsAdapterEmitter
    {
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

        private static string FunctionPointer(FSTSFunction Function) =>
            $"{ActualReturn(Function.ReturnType)} (*)({string.Join(", ", Function.Parameters.Select(Parameter => Parameter.Type.NativeType))})";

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
            int RequiredArguments = RequiredArgumentCount(Function.Parameters, Function.Defaults, Function.Async);
            Result.AppendLine($"        Entry.RequiredArguments = {(RequiredArguments == Function.Parameters.Length ? "TI::Function::FullArguments" : RequiredArguments.ToString())};");
            Result.AppendLine("        Entry.Invoke = [](std::span<const std::any> Args) -> std::any");
            Result.AppendLine("        {");
            int Required = RequiredArgumentCount(Function.Parameters, Function.Defaults, Function.Async);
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
                    else if (Parameter.Type.Kind == FTSTypeKind.CancellationToken)
                    {
                        Result.AppendLine($"                auto Value{Index} = TSArgument<::AgentEngine::FCancellationToken>(Args, {Index});");
                        Arguments.Add($"Value{Index}");
                    }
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
                {
                    int DefaultFrom = Function.Parameters.Length - Function.Defaults;
                    for (int Missing = Count; Missing < Function.Parameters.Length; ++Missing)
                    {
                        int DefaultIndex = Missing - DefaultFrom;
                        if (DefaultIndex >= 0 && DefaultIndex < Function.DefaultValues.Length)
                            CallArguments.Add(Function.DefaultValues[DefaultIndex]);
                        else if (Function.Parameters[Missing].Type.Kind == FTSTypeKind.CancellationToken)
                            CallArguments.Add("::AgentEngine::FCancellationToken{}");
                    }
                }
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
    }
}
