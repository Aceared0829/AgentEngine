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

        public static string Emit(string Module, FSTypeScriptModule Data)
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
                .ToArray();
            var Delegates = Resolved.Delegates
                .OrderBy(Delegate => Delegate.NativeName, StringComparer.Ordinal)
                .Select(Delegate => new FExternalMetadata.MetaDelegate(
                    Delegate.NativeName,
                    Delegate.NativeType,
                    Delegate.Name,
                    Delegate.TSPath,
                    FunctionLiteralType(Module, Delegate)))
                .ToArray();
            var Document = new FExternalMetadata.MetaDocument(1, Module, Types, Delegates);
            return JsonSerializer.Serialize(Document, FExternalMetadata.JsonOptions) + "\n";
        }
    }
}
