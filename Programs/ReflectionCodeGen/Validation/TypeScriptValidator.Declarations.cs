namespace AgentEngine.ReflectionCodeGen
{
    internal static partial class TypeScriptValidator
    {
        private static void ValidateDeclarations(FSTypeScriptModule Module,
            IReadOnlyDictionary<string, FDelegateModel> RegisteredDelegates, DiagnosticBag Diagnostics)
        {
            foreach (var Type in Module.Types)
            {
                if (Type.IsInterface)
                {
                    if (!Type.Subclassable)
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptInterface,
                            SourceLocation.FromOrigin(Type.Origin),
                            $"AGENT_INTERFACE '{Type.NativeName}' must be subclassable");
                    }
                    if (Type.IsFinal)
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptInterface,
                            SourceLocation.FromOrigin(Type.Origin),
                            $"AGENT_INTERFACE '{Type.NativeName}' cannot be final");
                    }
                    if (Type.HasDeletedDestructor || Type.HasPrivateDestructor ||
                        !(Type.HasVirtualDestructor || InheritsVirtualDestructor(Type, Module)))
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptInterface,
                            SourceLocation.FromOrigin(Type.Origin),
                            $"AGENT_INTERFACE '{Type.NativeName}' requires an accessible virtual destructor");
                    }
                    if (Type.Properties.Any(Property => !Property.Static))
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptInterface,
                            SourceLocation.FromOrigin(Type.Origin),
                            $"AGENT_INTERFACE '{Type.NativeName}' cannot expose non-static data members");
                    }
                    if (InheritsDataMembers(Type, Module))
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptInterface,
                            SourceLocation.FromOrigin(Type.Origin),
                            $"AGENT_INTERFACE '{Type.NativeName}' cannot inherit data members from a base type");
                    }
                    foreach (var Constructor in Type.Constructors)
                    {
                        // Protected 会被接口/抽象类强制置位；公开构造必须检查原始访问级别。
                        if (Constructor.Access == AccessKind.Public)
                        {
                            Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptInterface,
                                SourceLocation.FromOrigin(Constructor.Origin),
                                $"AGENT_INTERFACE '{Type.NativeName}' cannot expose a public constructor");
                        }
                    }
                    foreach (var Method in Type.Methods)
                    {
                        if (!Method.Static && !Method.PureVirtual)
                        {
                            Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptInterface,
                                SourceLocation.FromOrigin(Method.Origin),
                                $"AGENT_INTERFACE '{Type.NativeName}' method '{Method.NativeName}' must be pure virtual");
                        }
                    }
                }
                if (Type.Kind == "Struct" && !Type.IsAggregate)
                {
                    Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                        SourceLocation.FromOrigin(Type.Origin),
                        "TypeScript stage 2 structs must be aggregates");
                }
                if (Type.Kind == "Class" && Type.HasDeletedDestructor)
                {
                    Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptDeclaration,
                        SourceLocation.FromOrigin(Type.Origin),
                        $"class '{Type.NativeName}' has a deleted destructor and cannot be wrapped");
                }
                if (Type.Subclassable && Type.IsFinal)
                {
                    Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptInheritance,
                        SourceLocation.FromOrigin(Type.Origin),
                        $"TSSubclassable cannot be used on final class '{Type.NativeName}'");
                }
                if (Type.Subclassable && Type.HasPrivateDestructor)
                {
                    Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptInheritance,
                        SourceLocation.FromOrigin(Type.Origin),
                        $"TSSubclassable class '{Type.NativeName}' has a private destructor");
                }
                if (Type.Subclassable && Type.Constructors.Length == 0)
                {
                    Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptConstructor,
                        SourceLocation.FromOrigin(Type.Origin),
                        $"TSSubclassable class '{Type.NativeName}' requires an exported AGENT_CONSTRUCTOR(TSExport)");
                }

                foreach (var Method in Type.Methods)
                {
                    string Origin = Method.Origin;
                    string NativePath = Method.NativePath;
                    if (Type.Kind == "Struct")
                    {
                        Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                            SourceLocation.FromOrigin(Origin),
                            "struct methods are not supported in TypeScript stage 2");
                    }
                    if (Method.Override)
                    {
                        if (Method.Static)
                        {
                            Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOverride,
                                SourceLocation.FromOrigin(Origin),
                                "TSOverride requires a non-static virtual method");
                        }
                        if (!Method.IsVirtual)
                        {
                            Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOverride,
                                SourceLocation.FromOrigin(Origin),
                                "TSOverride requires a virtual method");
                        }
                        if (Method.IsFinal)
                        {
                            Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOverride,
                                SourceLocation.FromOrigin(Origin),
                                "TSOverride cannot be used on a final method");
                        }
                        switch (Method.ExceptionSpec)
                        {
                            case ExceptionSpecKind.Noexcept:
                            case ExceptionSpecKind.NoThrow:
                            case ExceptionSpecKind.DynamicNone:
                                Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOverride,
                                    SourceLocation.FromOrigin(Origin),
                                    "TSOverride methods with non-throwing exception specifications are not supported in TypeScript stage 3");
                                break;
                            case ExceptionSpecKind.Computed:
                                if (Method.ComputedNoexcept is "true" or "1")
                                {
                                    Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOverride,
                                        SourceLocation.FromOrigin(Origin),
                                        "TSOverride methods with non-throwing exception specifications are not supported in TypeScript stage 3");
                                }
                                else if (Method.ComputedNoexcept is not ("false" or "0"))
                                {
                                    Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOverride,
                                        SourceLocation.FromOrigin(Origin),
                                        "TSOverride methods with computed noexcept specifications other than noexcept(false) are not supported in TypeScript stage 3");
                                }
                                break;
                            case ExceptionSpecKind.Other:
                                Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOverride,
                                    SourceLocation.FromOrigin(Origin),
                                    "TSOverride methods with exception specifications are not supported in TypeScript stage 3");
                                break;
                        }
                        if (!Type.Subclassable)
                        {
                            Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOverride,
                                SourceLocation.FromOrigin(Origin),
                                "TSOverride requires TSSubclassable on the class");
                        }
                        foreach (var Parameter in Method.Parameters)
                        {
                            if (Parameter.Type.NativeType.StartsWith("std::unique_ptr<", StringComparison.Ordinal))
                            {
                                Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOverride,
                                    SourceLocation.FromOrigin(Origin),
                                    "std::unique_ptr parameters are not supported for TSOverride methods in TypeScript stage 3");
                            }
                        }
                        if (Method.ReturnType.Expected)
                        {
                            Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOverride,
                                SourceLocation.FromOrigin(Origin),
                                "std::expected return values are not supported for TSOverride methods in TypeScript stage 3");
                        }
                        if (Method.ReturnType.UniquePtr)
                        {
                            Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOverride,
                                SourceLocation.FromOrigin(Origin),
                                "std::unique_ptr return values are not supported for TSOverride methods in TypeScript stage 3");
                        }
                        if (Method.ReturnType.IsReference && Method.ReturnType.Kind != FTSTypeKind.Class)
                        {
                            Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOverride,
                                SourceLocation.FromOrigin(Origin),
                                "TSOverride methods returning non-class references are not supported in TypeScript stage 3");
                        }
                    }
                    if (Method.Async && Method.Override)
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOption,
                            SourceLocation.FromOrigin(Origin),
                            "TSAsync cannot be combined with TSOverride");
                    }
                    if (Method.IsPureVirtual && Type.Subclassable && !Method.Override)
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptInheritance,
                            SourceLocation.FromOrigin(Origin),
                            $"TSSubclassable class pure virtual method '{Method.NativeName}' must be marked AGENT_FUNCTION(TSExport, TSOverride)");
                    }
                    if (Method.IsVariadic)
                    {
                        Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                            SourceLocation.FromOrigin(Origin),
                            "variadic methods are not supported");
                    }
                    if (Method.IsRValueQualified)
                    {
                        Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                            SourceLocation.FromOrigin(Origin),
                            "rvalue-qualified methods are not supported");
                    }
                    if (!Method.Static && Method.ReturnType.UniquePtr)
                    {
                        Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                            SourceLocation.FromOrigin(Origin),
                            "instance methods returning std::unique_ptr are not supported in TypeScript stage 2 (std::any cannot hold move-only results); use a free function or static member");
                    }
                    if (!Method.Static && Method.ReturnType.Kind == FTSTypeKind.Class && Method.ReturnType.IsReference)
                    {
                        Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                            SourceLocation.FromOrigin(Origin),
                            "member methods returning class references are not supported in TypeScript stage 2 (object identity/lifetime)");
                    }
                    if (!Method.DefaultsAreLiteral)
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptDefault,
                            SourceLocation.FromOrigin(Origin),
                            "TypeScript method defaults must be literals");
                    }
                    if (ContainsDelegate(Method.ReturnType))
                    {
                        Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                            SourceLocation.FromOrigin(Origin),
                            $"delegate return type is not supported for method '{Method.NativePath}'");
                    }
                    foreach (var Parameter in Method.Parameters)
                    {
                        if (!ContainsDelegate(Parameter.Type))
                            continue;
                        if (Parameter.Type.Kind != FTSTypeKind.Delegate)
                        {
                            Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                                SourceLocation.FromOrigin(Origin),
                                $"delegate inside container/optional is not supported: {Method.NativePath}.{Parameter.Name}");
                        }
                        if (Method.Override)
                        {
                            Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOverride,
                                SourceLocation.FromOrigin(Origin),
                                "delegate parameters are not supported for TSOverride methods");
                        }
                    }
                }

                foreach (var Pending in Type.PureVirtuals)
                {
                    var Matching = Type.Methods.Where(Method =>
                        FSTSSignatureKey.MethodKey(Method) == Pending.Key).ToArray();
                    if (Matching.Any(Method => Method.Override) ||
                        Matching.Any(Method => Method.IsPureVirtual))
                        continue;
                    if (Type.IsInterface)
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptInterface,
                            SourceLocation.FromOrigin(Type.Origin),
                            $"AGENT_INTERFACE '{Type.NativeName}' pure virtual method '{Pending.Name}' must be exported with AGENT_FUNCTION(TSExport)");
                    }
                    else if (Type.Subclassable)
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptInheritance,
                            SourceLocation.FromOrigin(Type.Origin),
                            $"TSSubclassable class '{Type.NativeName}' pure virtual method '{Pending.Name}' must be marked AGENT_FUNCTION(TSExport, TSOverride)");
                    }
                }

                foreach (var Constructor in Type.Constructors)
                {
                    string Origin = Constructor.Origin;
                    if (Type.Kind == "Struct")
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptConstructor,
                            SourceLocation.FromOrigin(Origin),
                            "struct constructors are not supported; use an aggregate literal");
                    }
                    if (Type.IsAbstract && !Type.Subclassable)
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptConstructor,
                            SourceLocation.FromOrigin(Origin),
                            $"abstract class '{Type.NativeName}' cannot expose a TypeScript constructor");
                    }
                    if (Constructor.IsDeleted)
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptConstructor,
                            SourceLocation.FromOrigin(Origin),
                            "deleted constructor cannot be exported to TypeScript");
                    }
                    if (Constructor.Access == AccessKind.Private)
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptConstructor,
                            SourceLocation.FromOrigin(Origin),
                            "private constructors cannot be exported to TypeScript");
                    }
                    if (Constructor.Protected && !Type.Subclassable)
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptConstructor,
                            SourceLocation.FromOrigin(Origin),
                            "protected constructors require TSSubclassable");
                    }
                    if (Constructor.IsVariadic)
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptConstructor,
                            SourceLocation.FromOrigin(Origin),
                            "variadic constructors are not supported");
                    }
                    if (Type.Subclassable && !Constructor.DefaultsAreLiteral)
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptDefault,
                            SourceLocation.FromOrigin(Origin),
                            "TypeScript subclassable constructor defaults must be literals");
                    }
                    foreach (var Parameter in Constructor.Parameters)
                    {
                        if (ContainsDelegate(Parameter.Type) && Parameter.Type.Kind != FTSTypeKind.Delegate)
                        {
                            Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                                SourceLocation.FromOrigin(Origin),
                                $"delegate inside container/optional is not supported: constructor.{Parameter.Name}");
                        }
                    }
                }

                foreach (var Property in Type.Properties)
                {
                    string Origin = Property.Origin;
                    if (Type.Kind == "Struct" && Property.Static)
                    {
                        Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                            SourceLocation.FromOrigin(Origin),
                            "static struct fields are not supported in TypeScript stage 2");
                    }
                    if (!Property.ReadOnly && Property.IsConst)
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptProperty,
                            SourceLocation.FromOrigin(Origin),
                            $"TSReadWrite cannot be used on const member {Property.NativePath}");
                    }
                    if (Property.Static && Property.Type.IsReference)
                    {
                        Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                            SourceLocation.FromOrigin(Origin),
                            $"static reference value '{Property.NativePath}' is not supported in TypeScript stage 2");
                    }
                    if (Property.Type.Kind == FTSTypeKind.Class && Property.Type.IsReference)
                    {
                        Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                            SourceLocation.FromOrigin(Origin),
                            $"class reference property '{Property.NativePath}' is not supported in TypeScript stage 2");
                    }
                    if (Type.Kind == "Struct" && Property.Type.IsReference)
                    {
                        Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                            SourceLocation.FromOrigin(Origin),
                            $"struct reference property '{Property.NativePath}' is not supported in TypeScript stage 2");
                    }
                    if (ContainsDelegate(Property.Type))
                    {
                        if (Type.Kind == "Struct")
                        {
                            Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                                SourceLocation.FromOrigin(Origin),
                                $"delegate fields in TypeScript structs are not supported: {Property.NativePath}");
                        }
                        else if (Property.Type.Kind != FTSTypeKind.Delegate)
                        {
                            Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                                SourceLocation.FromOrigin(Origin),
                                $"delegate inside container/optional is not supported: {Property.NativePath}");
                        }
                    }
                    if (Property.EventOnly)
                    {
                        if (Property.Type.Kind != FTSTypeKind.Delegate)
                        {
                            Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOption,
                                SourceLocation.FromOrigin(Origin),
                                $"TSEvent requires a TMulticastDelegate property on {Property.NativePath}");
                        }
                        else if (!IsMulticastDelegate(Property.Type, RegisteredDelegates))
                        {
                            Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOption,
                                SourceLocation.FromOrigin(Origin),
                                $"TSEvent requires TMulticastDelegate on property {Property.NativePath}");
                        }
                    }
                }
            }

            foreach (var Function in Module.Functions.Where(Function => !Function.StaticMethod))
            {
                if (Function.IsVariadic)
                {
                    Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                        SourceLocation.FromOrigin(Function.Origin),
                        "variadic functions are not supported");
                }
                if (Function.Override)
                {
                    Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOverride,
                        SourceLocation.FromOrigin(Function.Origin),
                        "TSOverride is only valid on member methods");
                }
                if (Function.Async && Function.Override)
                {
                    Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOption,
                        SourceLocation.FromOrigin(Function.Origin),
                        "TSAsync cannot be combined with TSOverride");
                }
                if (!Function.DefaultsAreLiteral)
                {
                    Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptDefault,
                        SourceLocation.FromOrigin(Function.Origin),
                        "TypeScript function defaults must be literals");
                }
                if (ContainsDelegate(Function.ReturnType))
                {
                    Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                        SourceLocation.FromOrigin(Function.Origin),
                        $"delegate return type is not supported for function '{Function.NativeName}'");
                }
                foreach (var Parameter in Function.Parameters)
                {
                    if (ContainsDelegate(Parameter.Type) && Parameter.Type.Kind != FTSTypeKind.Delegate)
                    {
                        Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                            SourceLocation.FromOrigin(Function.Origin),
                            $"delegate inside container/optional is not supported: {Function.NativeName}.{Parameter.Name}");
                    }
                }
            }

            foreach (var Value in Module.StaticValues)
            {
                if (!Value.ReadOnly && Value.IsConst)
                {
                    Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptProperty,
                        SourceLocation.FromOrigin(Value.Origin),
                        $"TSReadWrite cannot be used on const variable {Value.NativePath}");
                }
                if (Value.Type.Kind == FTSTypeKind.Class && Value.Type.IsReference)
                {
                    Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                        SourceLocation.FromOrigin(Value.Origin),
                        $"class reference property/value '{Value.NativePath}' is not supported in TypeScript stage 2");
                }
                if (Value.Type.IsReference)
                {
                    Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                        SourceLocation.FromOrigin(Value.Origin),
                        $"static reference value '{Value.NativePath}' is not supported in TypeScript stage 2");
                }
                if (ContainsDelegate(Value.Type) && Value.Type.Kind != FTSTypeKind.Delegate)
                {
                    Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                        SourceLocation.FromOrigin(Value.Origin),
                        $"delegate inside container/optional is not supported: {Value.NativePath}");
                }
                if (Value.EventOnly)
                {
                    if (Value.Type.Kind != FTSTypeKind.Delegate)
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOption,
                            SourceLocation.FromOrigin(Value.Origin),
                            $"TSEvent requires a TMulticastDelegate property on {Value.NativePath}");
                    }
                    else if (!IsMulticastDelegate(Value.Type, RegisteredDelegates))
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOption,
                            SourceLocation.FromOrigin(Value.Origin),
                            $"TSEvent requires TMulticastDelegate on property {Value.NativePath}");
                    }
                }
            }
        }

        private static bool ContainsCancellationToken(FSType Type)
        {
            if (Type.Kind == FTSTypeKind.CancellationToken)
                return true;
            return (Type.Element != null && ContainsCancellationToken(Type.Element)) ||
                   (Type.Key != null && ContainsCancellationToken(Type.Key)) ||
                   (Type.Value != null && ContainsCancellationToken(Type.Value)) ||
                   (Type.Alternatives != null && Type.Alternatives.Any(ContainsCancellationToken));
        }

        private static bool IsCancellationParameter(FSType Type) =>
            Type.Kind == FTSTypeKind.CancellationToken && !Type.IsPointer &&
            !(Type.IsReference && !Type.ReadOnly);

        private static void RejectCancellation(DiagnosticBag Diagnostics, string Origin, FSType Type, string Where)
        {
            if (!ContainsCancellationToken(Type))
                return;
            Diagnostics.Error(DiagnosticCodes.InvalidCancellationTokenUse,
                SourceLocation.FromOrigin(Origin),
                $"FCancellationToken cannot be used as {Where}: '{Type.NativeType}'");
        }

        private static void ValidateCancellationTokens(FSTypeScriptModule Module, DiagnosticBag Diagnostics)
        {
            foreach (var Type in Module.Types)
            {
                foreach (var Property in Type.Properties)
                    RejectCancellation(Diagnostics, Property.Origin, Property.Type, "a field or property");
                foreach (var Method in Type.Methods)
                {
                    RejectCancellation(Diagnostics, Method.Origin, Method.ReturnType, "a return value");
                    foreach (var Parameter in Method.Parameters)
                    {
                        if (!ContainsCancellationToken(Parameter.Type))
                            continue;
                        if (Method.Override || !IsCancellationParameter(Parameter.Type))
                        {
                            RejectCancellation(Diagnostics, Method.Origin, Parameter.Type,
                                Method.Override ? "a TSOverride parameter" : "a parameter");
                        }
                    }
                }
                foreach (var Constructor in Type.Constructors)
                {
                    foreach (var Parameter in Constructor.Parameters)
                    {
                        if (ContainsCancellationToken(Parameter.Type) && !IsCancellationParameter(Parameter.Type))
                            RejectCancellation(Diagnostics, Constructor.Origin, Parameter.Type, "a constructor parameter");
                    }
                }
            }
            foreach (var Function in Module.Functions)
            {
                RejectCancellation(Diagnostics, Function.Origin, Function.ReturnType, "a return value");
                foreach (var Parameter in Function.Parameters)
                {
                    if (!ContainsCancellationToken(Parameter.Type))
                        continue;
                    if (Function.Override || !IsCancellationParameter(Parameter.Type))
                    {
                        RejectCancellation(Diagnostics, Function.Origin, Parameter.Type,
                            Function.Override ? "a TSOverride parameter" : "a parameter");
                    }
                }
            }
            foreach (var Value in Module.StaticValues)
                RejectCancellation(Diagnostics, Value.Origin, Value.Type, "a static value");
            foreach (var Delegate in Module.Delegates)
            {
                RejectCancellation(Diagnostics, Delegate.Origin, Delegate.ReturnType, "a delegate return value");
                foreach (var Parameter in Delegate.Parameters)
                    RejectCancellation(Diagnostics, Delegate.Origin, Parameter.Type, "a delegate parameter");
            }
        }

    }
}
