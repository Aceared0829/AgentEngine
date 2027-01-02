using System.Text.Json;

namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>为每个反射目标生成确定性的跨模块元数据清单。</summary>
    internal static class ReflectionMetaEmitter
    {
        private static string NamespaceOf(string Path)
        {
            int Dot = Path.LastIndexOf('.');
            return Dot < 0 ? "" : Path[..Dot];
        }

        private static string? ReadOnlyPath(FSTSType Type)
        {
            if (Type.Kind != "Class")
                return null;
            string Prefix = NamespaceOf(Type.TSPath);
            return (Prefix.Length == 0 ? "" : Prefix + ".") + "ReadOnly" + Type.Name;
        }

        private static string FunctionLiteralType(string Module, FDelegateModel Delegate)
        {
            string Parameters = string.Join(", ", Delegate.Parameters.Select(Parameter =>
                $"{Parameter.Name}: {Parameter.Type.TSType}"));
            // 下游以模块命名空间别名导入本模块；自引用和跨模块类型都必须带模块限定。
            return $"{Module}.{Delegate.TSPath} | (({Parameters}) => {Delegate.ReturnType.TSType})";
        }


        private static bool UsesCancellation(FSType Type)
        {
            if (Type.Kind == FTSTypeKind.CancellationToken)
                return true;
            return (Type.Element != null && UsesCancellation(Type.Element)) ||
                   (Type.Key != null && UsesCancellation(Type.Key)) ||
                   (Type.Value != null && UsesCancellation(Type.Value)) ||
                   (Type.Alternatives != null && Type.Alternatives.Any(UsesCancellation));
        }

        private static bool UsesCancellation(FSTypeScriptModule Data)
        {
            bool ParametersUse(IEnumerable<FSTSParameter> Parameters) =>
                Parameters.Any(Parameter => UsesCancellation(Parameter.Type));
            if (Data.Functions.Any(Function => UsesCancellation(Function.ReturnType) || ParametersUse(Function.Parameters)))
                return true;
            foreach (var Type in Data.Types)
            {
                if (Type.Properties.Any(Property => UsesCancellation(Property.Type)) ||
                    Type.Methods.Any(Method => UsesCancellation(Method.ReturnType) || ParametersUse(Method.Parameters)) ||
                    Type.Constructors.Any(Constructor => ParametersUse(Constructor.Parameters)) ||
                    Type.StaticValues.Any(Value => UsesCancellation(Value.Type)))
                    return true;
            }
            if (Data.StaticValues.Any(Value => UsesCancellation(Value.Type)))
                return true;
            return Data.Delegates.Any(Delegate =>
                UsesCancellation(Delegate.ReturnType) || ParametersUse(Delegate.Parameters));
        }

        public static string Emit(string Module, FSTypeScriptModule Data,
            IReadOnlyList<FReflectedType>? Reflected = null)
        {
            var Resolved = TypeScriptModuleResolver.ResolveForMetadata(Data, Module);
            var Types = Resolved.Types
                .OrderBy(Type => Type.NativeName, StringComparer.Ordinal)
                .Select(Type => new FExternalMetadata.MetaType(
                    Type.NativeName,
                    Type.Name,
                    Type.TSPath,
                    Type.IsInterface ? "Interface" : Type.Kind,
                    ReadOnlyPath(Type)))
                .ToList();
            if (UsesCancellation(Data))
            {
                Types.Add(new FExternalMetadata.MetaType(
                    "AgentEngine::FCancellationToken",
                    "CancellationToken",
                    "CancellationToken",
                    "Builtin",
                    null));
                Types.Sort((Left, Right) => string.CompareOrdinal(Left.NativeName, Right.NativeName));
            }
            var Delegates = Resolved.Delegates
                .OrderBy(Delegate => Delegate.NativeName, StringComparer.Ordinal)
                .Select(Delegate => new FExternalMetadata.MetaDelegate(
                    Delegate.NativeName,
                    Delegate.NativeType,
                    Delegate.Name,
                    Delegate.TSPath,
                    FunctionLiteralType(Module, Delegate)))
                .ToArray();
            var CliTypes = (Reflected ?? [])
                .Where(Type => Type.Kind is "Struct" or "Enum")
                .OrderBy(Type => Type.Name, StringComparer.Ordinal)
                .Select(Type => new FExternalMetadata.MetaCliType(Type.Name, Type.Kind))
                .ToArray();
            var Document = new FExternalMetadata.MetaDocument(1, Module, Types.ToArray(), Delegates, CliTypes);
            return JsonSerializer.Serialize(Document, FExternalMetadata.JsonOptions) + "\n";
        }
    }
}
