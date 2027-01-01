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

        private static string FunctionLiteralType(FDelegateModel Delegate)
        {
            string Parameters = string.Join(", ", Delegate.Parameters.Select(Parameter =>
                $"{Parameter.Name}: {Parameter.Type.TSType}"));
            return $"{Delegate.TSPath} | (({Parameters}) => {Delegate.ReturnType.TSType})";
        }

        public static string Emit(string Module, FSTypeScriptModule Data)
        {
            var Types = Data.Types
                .OrderBy(Type => Type.NativeName, StringComparer.Ordinal)
                .Select(Type => new FExternalMetadata.MetaType(
                    Type.NativeName,
                    Type.Name,
                    Type.TSPath,
                    Type.IsInterface ? "Interface" : Type.Kind,
                    ReadOnlyPath(Type)))
                .ToArray();
            var Delegates = Data.Delegates
                .OrderBy(Delegate => Delegate.NativeName, StringComparer.Ordinal)
                .Select(Delegate => new FExternalMetadata.MetaDelegate(
                    Delegate.NativeName,
                    Delegate.NativeType,
                    Delegate.Name,
                    Delegate.TSPath,
                    FunctionLiteralType(Delegate)))
                .ToArray();
            var Document = new FExternalMetadata.MetaDocument(1, Module, Types, Delegates);
            return JsonSerializer.Serialize(Document, FExternalMetadata.JsonOptions) + "\n";
        }
    }
}
