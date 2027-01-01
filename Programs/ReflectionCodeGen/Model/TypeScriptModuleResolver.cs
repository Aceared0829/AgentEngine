using System.Collections.Immutable;
namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>TS 模型的纯变换：解析命名空间相对引用和只读视图名；不生成 C++ 文本。</summary>
    internal static class TypeScriptModuleResolver
    {
        private static string CombinePath(string Prefix, string Name) => Prefix.Length == 0 ? Name : Prefix + "." + Name;

        public static FSTypeScriptModule Resolve(FSTypeScriptModule Data) =>
            ResolveCore(Data, null, true);

        /// <summary>
        /// 元数据模式保留完整 TS 路径并为模块内类型加上自身模块别名，供下游把 functionLiteralTsType
        /// 直接当作模块限定类型表达式使用。
        /// </summary>
        public static FSTypeScriptModule ResolveForMetadata(FSTypeScriptModule Data, string Module) =>
            ResolveCore(Data, Module, false);

        private static string? FunctionTypeFromLiteral(string? Literal)
        {
            if (string.IsNullOrEmpty(Literal))
                return null;
            int Separator = Literal.IndexOf(" | ", StringComparison.Ordinal);
            if (Separator < 0)
                return null;
            string Function = Literal[(Separator + 3)..].Trim();
            if (Function.Length >= 2 && Function[0] == '(' && Function[^1] == ')' &&
                Function.Contains("=>", StringComparison.Ordinal))
                return Function[1..^1].Trim();
            return Function;
        }

        private static FSTypeScriptModule ResolveCore(FSTypeScriptModule Data, string? ModulePrefix, bool bStripNamespace)
        {
            string NamespaceOf(string Path)
            {
                int Dot = Path.LastIndexOf('.');
                return Dot < 0 ? "" : Path[..Dot];
            }
            string Qualify(string Path, string CurrentNamespace)
            {
                if (ModulePrefix != null)
                    return CombinePath(ModulePrefix, Path);
                if (bStripNamespace && CurrentNamespace.Length > 0 &&
                    Path.StartsWith(CurrentNamespace + ".", StringComparison.Ordinal))
                    return Path[(CurrentNamespace.Length + 1)..];
                return Path;
            }
            FSType Resolve(FSType Type, string CurrentNamespace, bool bEventOnly = false)
            {
                var Resolved = Type;
                if (Type.Element != null)
                    Resolved = Resolved with { Element = Resolve(Type.Element, CurrentNamespace) };
                if (Type.Key != null)
                    Resolved = Resolved with { Key = Resolve(Type.Key, CurrentNamespace) };
                if (Type.Value != null)
                    Resolved = Resolved with { Value = Resolve(Type.Value, CurrentNamespace) };
                if (Type.Alternatives != null)
                    Resolved = Resolved with { Alternatives = Type.Alternatives.Select(Alternative =>
                        Resolve(Alternative, CurrentNamespace)).ToArray() };
                string Array(string Element) =>
                    (Element.Contains(" | ", StringComparison.Ordinal) ? "(" + Element + ")" : Element) + "[]";
                switch (Type.Kind)
                {
                    case FTSTypeKind.Optional:
                        return Resolved with { TSType = Resolved.Element!.TSType + " | undefined" };
                    case FTSTypeKind.Sequence:
                    case FTSTypeKind.FixedArray:
                        return Resolved with { TSType = Array(Resolved.Element!.TSType) };
                    case FTSTypeKind.Map:
                        return Resolved with { TSType = $"Map<{Resolved.Key!.TSType}, {Resolved.Value!.TSType}>" };
                    case FTSTypeKind.Set:
                        return Resolved with { TSType = $"Set<{Resolved.Element!.TSType}>" };
                    case FTSTypeKind.Monostate:
                        return Resolved with { TSType = "undefined" };
                    case FTSTypeKind.ByteBuffer:
                        return Resolved with { TSType = "Uint8Array" };
                    case FTSTypeKind.Variant:
                        return Resolved with { TSType = string.Join(" | ",
                            Resolved.Alternatives!.Select(Alternative => Alternative.TSType)) };
                }
                if (Type.External)
                {
                    if (Type.Kind == FTSTypeKind.Delegate && bEventOnly)
                    {
                        string? FunctionType = Type.DelegateFunctionType ?? FunctionTypeFromLiteral(Type.TSType);
                        if (!string.IsNullOrEmpty(FunctionType))
                            return Resolved with { TSType = $"EventDelegate<{FunctionType}>" };
                    }
                    return Resolved;
                }
                if (Type.NativeName == null)
                    return Resolved;
                if (Type.Kind == FTSTypeKind.Delegate)
                {
                    var Delegate = Data.Delegates.FirstOrDefault(Candidate => Candidate.NativeName == Type.NativeName);
                    if (Delegate == null)
                        return Resolved;
                    if (bEventOnly)
                    {
                        string ParametersTS = string.Join(", ", Delegate.Parameters.Select(Parameter =>
                            $"{Parameter.Name}: {Resolve(Parameter.Type, CurrentNamespace).TSType}"));
                        string ReturnTS = Resolve(Delegate.ReturnType, CurrentNamespace).TSType;
                        return Resolved with { TSType = $"EventDelegate<({ParametersTS}) => {ReturnTS}>" };
                    }
                    string DelegatePath = Qualify(Delegate.TSPath, CurrentNamespace);
                    if (Type.FunctionLiteral)
                    {
                        string ParametersTS = string.Join(", ", Delegate.Parameters.Select(Parameter =>
                            $"{Parameter.Name}: {Resolve(Parameter.Type, CurrentNamespace).TSType}"));
                        string ReturnTS = Resolve(Delegate.ReturnType, CurrentNamespace).TSType;
                        DelegatePath += " | ((" + ParametersTS + ") => " + ReturnTS + ")";
                    }
                    return Resolved with { TSType = DelegatePath };
                }
                var Export = Data.Types.FirstOrDefault(Candidate => Candidate.NativeName == Type.NativeName);
                if (Export == null)
                    return Resolved;
                string ExportPath = Export.TSPath;
                if (Type.Kind == FTSTypeKind.Class && Type.ReadOnly && !Type.UniquePtr)
                {
                    int Dot = ExportPath.LastIndexOf('.');
                    string Name = Export.Name;
                    ExportPath = CombinePath(NamespaceOf(ExportPath), "ReadOnly" + Name);
                }
                ExportPath = Qualify(ExportPath, CurrentNamespace);
                return Resolved with { TSType = ExportPath + (Type.IsPointer ? " | null" : "") };
            }
            ImmutableArray<FSTSParameter> Parameters(IReadOnlyList<FSTSParameter> Items, string CurrentNamespace) => Items
                .Select(Parameter => Parameter with { Type = Resolve(Parameter.Type, CurrentNamespace) }).ToImmutableArray();
            var Types = Data.Types.Select(Type =>
            {
                string CurrentNamespace = NamespaceOf(Type.TSPath);
                var ResolvedType = Type with
                {
                    Properties = Type.Properties.Select(Property =>
                        Property with { Type = Resolve(Property.Type, CurrentNamespace, Property.EventOnly) }).ToImmutableArray(),
                    Methods = Type.Methods.Select(Method => Method with
                    {
                        ReturnType = Resolve(Method.ReturnType, CurrentNamespace),
                        Parameters = Parameters(Method.Parameters, CurrentNamespace)
                    }).ToImmutableArray(),
                    Constructors = Type.Constructors.Select(Constructor =>
                        Constructor with { Parameters = Parameters(Constructor.Parameters, CurrentNamespace) }).ToImmutableArray()
                };
                if (!string.IsNullOrEmpty(Type.BaseNativeName) && string.IsNullOrEmpty(Type.BaseTSType))
                {
                    var Base = Data.Types.FirstOrDefault(Candidate => Candidate.NativeName == Type.BaseNativeName);
                    if (Base != null)
                        ResolvedType = ResolvedType with { BaseTSType = Qualify(Base.TSPath, CurrentNamespace) };
                }
                return ResolvedType;
            }).ToImmutableArray();
            var Functions = Data.Functions.Select(Function =>
            {
                string CurrentNamespace = NamespaceOf(Function.TSPath);
                return Function with
                {
                    ReturnType = Resolve(Function.ReturnType, CurrentNamespace),
                    Parameters = Parameters(Function.Parameters, CurrentNamespace)
                };
            }).ToImmutableArray();
            var StaticValues = Data.StaticValues.Select(Value =>
                Value with { Type = Resolve(Value.Type, NamespaceOf(Value.TSPath), Value.EventOnly) }).ToImmutableArray();
            var Delegates = Data.Delegates.Select(Delegate =>
            {
                string CurrentNamespace = NamespaceOf(Delegate.TSPath);
                return Delegate with
                {
                    ReturnType = Resolve(Delegate.ReturnType, CurrentNamespace),
                    Parameters = Parameters(Delegate.Parameters, CurrentNamespace)
                };
            }).ToImmutableArray();
            return Data with { Types = Types, Functions = Functions, StaticValues = StaticValues, Delegates = Delegates };
        }
    }
}
