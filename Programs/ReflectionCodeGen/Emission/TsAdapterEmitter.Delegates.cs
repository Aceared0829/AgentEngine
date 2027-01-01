using System.Text;

namespace AgentEngine.ReflectionCodeGen
{
    internal static partial class TsAdapterEmitter
    {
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
    }
}
