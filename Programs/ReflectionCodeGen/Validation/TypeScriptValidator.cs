namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>
    /// TypeScript 导出的纯内存校验器。不接触 libclang，只读取不可变/已构建的 IR 和诊断包。
    /// 所有检查都继续执行，单次校验可以报告全部独立错误。
    /// </summary>
    internal static class TypeScriptValidator
    {
        public static void Validate(FSTypeScriptModule Module, DiagnosticBag Diagnostics)
        {
            var Exports = new List<(string Path, string Origin, string Kind)>();
            Exports.AddRange(Module.Types.Select(Type => (Type.TSPath, Type.Origin, "type")));
            Exports.AddRange(Module.Functions.Select(Function => (Function.TSPath, Function.Origin, "function")));
            Exports.AddRange(Module.StaticValues.Select(Value => (Value.TSPath, Value.Origin, "static value")));
            Exports.AddRange(Module.Delegates.Select(Delegate => (Delegate.TSPath, Delegate.Origin, "delegate")));

            // 可写全局静态值会派生 Get/Set 访问器函数；先在这里占用名字，避免发射期才发现冲突。
            var ExportNames = Exports.Select(Export => Export.Path).ToHashSet(StringComparer.Ordinal);
            string Combine(string Prefix, string Name) => Prefix.Length == 0 ? Name : Prefix + "." + Name;
            foreach (var Value in Module.StaticValues.Where(Value => Value.OwnerTSPath == null && !Value.Constant))
            {
                int Dot = Value.TSPath.LastIndexOf('.');
                string Prefix = Dot < 0 ? "" : Value.TSPath[..Dot];
                string Getter = Combine(Prefix, "Get" + char.ToUpperInvariant(Value.Name[0]) + Value.Name[1..]);
                if (!ExportNames.Add(Getter))
                {
                    Diagnostics.Error(DiagnosticCodes.DuplicateTypeScriptExport,
                        SourceLocation.FromOrigin(Value.Origin),
                        $"duplicate TypeScript export '{Getter}'");
                }
                if (!Value.ReadOnly)
                {
                    string Setter = Combine(Prefix, "Set" + char.ToUpperInvariant(Value.Name[0]) + Value.Name[1..]);
                    if (!ExportNames.Add(Setter))
                    {
                        Diagnostics.Error(DiagnosticCodes.DuplicateTypeScriptExport,
                            SourceLocation.FromOrigin(Value.Origin),
                            $"duplicate TypeScript export '{Setter}'");
                    }
                }
            }

            void CheckPath(string Path, string Origin)
            {
                foreach (string Segment in Path.Split('.'))
                {
                    if (!MacroAttributeParser.IsTSIdentifier(Segment))
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptIdentifier,
                            SourceLocation.FromOrigin(Origin),
                            $"invalid TypeScript identifier or namespace segment '{Segment}' in '{Path}'");
                        return;
                    }
                }
            }

            foreach (var Export in Exports)
                CheckPath(Export.Path, Export.Origin);
            foreach (var Type in Module.Types)
            {
                foreach (var Property in Type.Properties)
                    CheckPath(Property.TSPath, Property.Origin);
                foreach (var Method in Type.Methods)
                    CheckPath(Method.TSPath, Method.Origin);
            }
            foreach (var Delegate in Module.Delegates)
                CheckPath(Delegate.TSPath, Delegate.Origin);

            foreach (var Group in Exports.GroupBy(Export => Export.Path, StringComparer.Ordinal))
            {
                if (Group.Count() > 1)
                {
                    Diagnostics.Error(DiagnosticCodes.DuplicateTypeScriptExport,
                        SourceLocation.FromOrigin(Group.First().Origin),
                        $"duplicate TypeScript export '{Group.Key}': " +
                        string.Join(", ", Group.Select(Export => Export.Kind)));
                }
            }

            foreach (var Type in Module.Types.Where(Type => Type.Kind == "Class"))
            {
                int Dot = Type.TSPath.LastIndexOf('.');
                string ReadOnlyPath = (Dot < 0 ? "" : Type.TSPath[..Dot] + ".") + "ReadOnly" + Type.Name;
                if (Exports.Any(Export => Export.Path == ReadOnlyPath && Export.Kind != "function"))
                {
                    Diagnostics.Error(DiagnosticCodes.TypeScriptExportConflict,
                        SourceLocation.FromOrigin(Type.Origin),
                        $"TypeScript export '{ReadOnlyPath}' conflicts with read-only view of '{Type.TSPath}'");
                }
            }

            foreach (var Type in Module.Types.Where(Type => Type.Kind == "Class"))
            {
                foreach (var Member in Type.Properties.Select(Property => Property.Name)
                    .Concat(Type.Methods.Select(Method => Method.Name)))
                {
                    if (Member is "dispose" or "constructor")
                    {
                        Diagnostics.Error(DiagnosticCodes.ReservedTypeScriptMember,
                            SourceLocation.FromOrigin(Type.Origin),
                            $"TypeScript class member name '{Member}' is reserved by the runtime wrapper");
                    }
                }
                foreach (var Function in Module.Functions.Where(Function => Function.StaticMethod && Function.OwnerNativeName == Type.NativeName))
                {
                    if (Function.Name is "dispose" or "constructor" or "prototype" or "length" or "name")
                    {
                        Diagnostics.Error(DiagnosticCodes.ReservedTypeScriptMember,
                            SourceLocation.FromOrigin(Function.Origin),
                            $"TypeScript static member name '{Function.Name}' is reserved by the runtime constructor");
                    }
                }
                foreach (var Value in Module.StaticValues.Where(Value => Value.NativeOwner == Type.NativeName))
                {
                    if (Value.Name is "dispose" or "constructor" or "prototype" or "length" or "name")
                    {
                        Diagnostics.Error(DiagnosticCodes.ReservedTypeScriptMember,
                            SourceLocation.FromOrigin(Value.Origin),
                            $"TypeScript static member name '{Value.Name}' is reserved by the runtime constructor");
                    }
                }
            }

            foreach (var Type in Module.Types)
            {
                var Members = Type.Properties.Select(Property => Property.TSPath)
                    .Concat(Type.Methods.Select(Method => Method.TSPath)).ToArray();
                foreach (var Group in Members.GroupBy(Path => Path, StringComparer.Ordinal))
                {
                    if (Group.Count() > 1)
                    {
                        Diagnostics.Error(DiagnosticCodes.DuplicateTypeScriptType,
                            SourceLocation.FromOrigin(Type.Origin),
                            $"duplicate TypeScript member '{Group.Key}'");
                    }
                }
            }

            var Registered = new Dictionary<string, FSTSType>(StringComparer.Ordinal);
            foreach (var Type in Module.Types)
            {
                if (!Registered.TryAdd(Type.NativeName, Type))
                {
                    Diagnostics.Error(DiagnosticCodes.DuplicateTypeScriptType,
                        SourceLocation.FromOrigin(Type.Origin),
                        $"duplicate native TypeScript type '{Type.NativeName}'");
                }
            }
            var RegisteredDelegates = new Dictionary<string, FDelegateModel>(StringComparer.Ordinal);
            var DelegateNativeTypes = new HashSet<string>(StringComparer.Ordinal);
            foreach (var Delegate in Module.Delegates)
            {
                if (!RegisteredDelegates.TryAdd(Delegate.NativeName, Delegate))
                {
                    Diagnostics.Error(DiagnosticCodes.DuplicateTypeScriptType,
                        SourceLocation.FromOrigin(Delegate.Origin),
                        $"duplicate delegate type '{Delegate.NativeName}'");
                }
                if (!DelegateNativeTypes.Add(Delegate.NativeType))
                {
                    Diagnostics.Error(DiagnosticCodes.DuplicateTypeScriptType,
                        SourceLocation.FromOrigin(Delegate.Origin),
                        $"duplicate delegate native type '{Delegate.NativeType}'");
                }
                if (Delegate.EventOnly && !Delegate.Multicast)
                {
                    Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOption,
                        SourceLocation.FromOrigin(Delegate.Origin),
                        $"TSEvent requires TMulticastDelegate on '{Delegate.NativeName}'");
                }
                if (Delegate.Multicast && Delegate.ReturnType.Kind != FTSTypeKind.Void)
                {
                    Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                        SourceLocation.FromOrigin(Delegate.Origin),
                        $"TMulticastDelegate '{Delegate.NativeName}' must return void");
                }
                if (Delegate.Multicast)
                {
                    foreach (var Parameter in Delegate.Parameters)
                    {
                        if (ContainsClassHandle(Parameter.Type, Module, new HashSet<string>(StringComparer.Ordinal)))
                        {
                            Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                                SourceLocation.FromOrigin(Delegate.Origin),
                                $"multicast delegate parameter '{Parameter.Name}' cannot contain class handles across threads");
                        }
                    }
                }
            }

            void CheckType(FSType Type, string Origin)
            {
                if (Type.Kind is FTSTypeKind.Class or FTSTypeKind.Struct or FTSTypeKind.Enum)
                {
                    if (Type.NativeName == null || !Registered.ContainsKey(Type.NativeName))
                    {
                        Diagnostics.Error(DiagnosticCodes.MissingTypeScriptType,
                            SourceLocation.FromOrigin(Origin),
                            $"referenced type '{Type.NativeName}' is not registered for TypeScript");
                    }
                }
                else if (Type.Kind == FTSTypeKind.Delegate &&
                         (Type.NativeName == null || !RegisteredDelegates.ContainsKey(Type.NativeName)))
                {
                    Diagnostics.Error(DiagnosticCodes.MissingTypeScriptType,
                        SourceLocation.FromOrigin(Origin),
                        $"referenced delegate type '{Type.NativeName}' is not registered for TypeScript");
                }
                foreach (var Child in new[] { Type.Element, Type.Key, Type.Value })
                {
                    if (Child != null)
                        CheckType(Child, Origin);
                }
            }

            foreach (var Type in Module.Types)
            {
                foreach (var Property in Type.Properties)
                    CheckType(Property.Type, Property.Origin);
                foreach (var Method in Type.Methods)
                {
                    CheckType(Method.ReturnType, Method.Origin);
                    foreach (var Parameter in Method.Parameters)
                        CheckType(Parameter.Type, Method.Origin);
                }
                foreach (var Constructor in Type.Constructors)
                    foreach (var Parameter in Constructor.Parameters)
                        CheckType(Parameter.Type, Constructor.Origin);
            }
            foreach (var Function in Module.Functions)
            {
                CheckType(Function.ReturnType, Function.Origin);
                foreach (var Parameter in Function.Parameters)
                    CheckType(Parameter.Type, Function.Origin);
            }
            foreach (var Value in Module.StaticValues)
                CheckType(Value.Type, Value.Origin);

            // 标量导出不能与命名空间/类静态成员共用同一路径。
            foreach (var Left in Exports)
            foreach (var Right in Exports)
            {
                if (Left.Path == Right.Path || !Right.Path.StartsWith(Left.Path + ".", StringComparison.Ordinal))
                    continue;
                bool bTypePrefix = Module.Types.Any(Type => Type.TSPath == Left.Path &&
                    (Module.Functions.Any(Function => Function.TSPath == Right.Path) ||
                     Module.StaticValues.Any(Value => Value.TSPath == Right.Path)));
                if (!bTypePrefix)
                {
                    Diagnostics.Error(DiagnosticCodes.TypeScriptExportConflict,
                        SourceLocation.FromOrigin(Right.Origin),
                        $"TypeScript export '{Right.Path}' conflicts with export '{Left.Path}'");
                }
            }

            ValidateDeclarations(Module, RegisteredDelegates, Diagnostics);
        }

        private static bool ContainsClassHandle(FSType Type, FSTypeScriptModule Module, HashSet<string> Seen)
        {
            if (Type.Kind == FTSTypeKind.Class)
                return true;
            if (Type.Kind == FTSTypeKind.Struct && Type.NativeName != null && Seen.Add(Type.NativeName))
            {
                var Struct = Module.Types.FirstOrDefault(Candidate =>
                    Candidate.NativeName == Type.NativeName && Candidate.Kind == "Struct");
                if (Struct != null && Struct.Properties.Any(Property => ContainsClassHandle(Property.Type, Module, Seen)))
                    return true;
            }
            foreach (var Child in new[] { Type.Element, Type.Key, Type.Value })
            {
                if (Child != null && ContainsClassHandle(Child, Module, Seen))
                    return true;
            }
            return false;
        }

        private static bool ContainsDelegate(FSType Type)
        {
            if (Type.Kind == FTSTypeKind.Delegate)
                return true;
            return (Type.Element != null && ContainsDelegate(Type.Element)) ||
                   (Type.Key != null && ContainsDelegate(Type.Key)) ||
                   (Type.Value != null && ContainsDelegate(Type.Value));
        }

        private static void ValidateDeclarations(FSTypeScriptModule Module,
            IReadOnlyDictionary<string, FDelegateModel> RegisteredDelegates, DiagnosticBag Diagnostics)
        {
            foreach (var Type in Module.Types)
            {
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
                        else if (Property.Type.NativeName != null &&
                                 RegisteredDelegates.TryGetValue(Property.Type.NativeName, out var EventDelegate) &&
                                 !EventDelegate.Multicast)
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
                    else if (Value.Type.NativeName != null &&
                             RegisteredDelegates.TryGetValue(Value.Type.NativeName, out var EventDelegate) &&
                             !EventDelegate.Multicast)
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptOption,
                            SourceLocation.FromOrigin(Value.Origin),
                            $"TSEvent requires TMulticastDelegate on property {Value.NativePath}");
                    }
                }
            }
        }
    }
}
