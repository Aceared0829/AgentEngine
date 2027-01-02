namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>
    /// TypeScript 导出的纯内存校验器。不接触 libclang，只读取不可变/已构建的 IR 和诊断包。
    /// 所有检查都继续执行，单次校验可以报告全部独立错误。
    /// </summary>
    internal static partial class TypeScriptValidator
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
            {
                CheckPath(Export.Path, Export.Origin);
                string TopLevel = Export.Path.Split('.')[0];
                if (TopLevel is "CancellationToken" or "CancellationSource" or "AbortSignalLike" or
                    "CancellationInput")
                {
                    Diagnostics.Error(DiagnosticCodes.ReservedTypeScriptMember,
                        SourceLocation.FromOrigin(Export.Origin),
                        $"TypeScript export name '{TopLevel}' is reserved by the cancellation runtime");
                }
            }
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

            var ValidatedVariants = new HashSet<string>(StringComparer.Ordinal);
            void CheckType(FSType Type, string Origin, bool bVariantAlternative = false)
            {
                if (Type.Kind == FTSTypeKind.Monostate && !bVariantAlternative)
                {
                    Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                        SourceLocation.FromOrigin(Origin),
                        "std::monostate is only supported as a std::variant alternative");
                }
                if (Type.ByteView && HasFixedSpanExtent(Type.NativeType))
                {
                    Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptType,
                        SourceLocation.FromOrigin(Origin),
                        $"fixed-extent std::span<const std::byte, N> is not supported: '{Type.NativeType}'");
                }
                if (!Type.External && Type.Kind is (FTSTypeKind.Class or FTSTypeKind.Struct or FTSTypeKind.Enum))
                {
                    if (Type.NativeName == null || !Registered.ContainsKey(Type.NativeName))
                    {
                        Diagnostics.Error(DiagnosticCodes.MissingTypeScriptType,
                            SourceLocation.FromOrigin(Origin),
                            $"referenced type '{Type.NativeName}' is not registered for TypeScript");
                    }
                }
                else if (!Type.External && Type.Kind == FTSTypeKind.Delegate &&
                         (Type.NativeName == null || !RegisteredDelegates.ContainsKey(Type.NativeName)))
                {
                    Diagnostics.Error(DiagnosticCodes.MissingTypeScriptType,
                        SourceLocation.FromOrigin(Origin),
                        $"referenced delegate type '{Type.NativeName}' is not registered for TypeScript");
                }
                if (Type.Kind == FTSTypeKind.Variant && ValidatedVariants.Add(Type.ValueType))
                    ValidateVariant(Type, Origin, Diagnostics);
                foreach (var Child in new[] { Type.Element, Type.Key, Type.Value })
                {
                    if (Child != null)
                        CheckType(Child, Origin);
                }
                if (Type.Alternatives != null)
                    foreach (var Alternative in Type.Alternatives)
                        CheckType(Alternative, Origin, true);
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
            foreach (var Delegate in Module.Delegates)
            {
                CheckType(Delegate.ReturnType, Delegate.Origin);
                foreach (var Parameter in Delegate.Parameters)
                    CheckType(Parameter.Type, Delegate.Origin);
            }

            ValidateCancellationTokens(Module, Diagnostics);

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
    }
}
