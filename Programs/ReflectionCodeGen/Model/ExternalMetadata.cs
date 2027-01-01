using System.Text.Encodings.Web;
using System.Text.Json;

namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>上游模块 metadata 中的类型条目；ImportSpecifier 由命令行映射补齐。</summary>
    internal sealed record FExternalTypeInfo(
        string Module,
        string NativeName,
        string Name,
        string TSPath,
        string Kind,
        string? ReadOnlyTSPath,
        string ImportSpecifier);

    /// <summary>上游模块 metadata 中的委托条目；FunctionLiteralTsType 用于参数位置的函数字面量联合。</summary>
    internal sealed record FExternalDelegateInfo(
        string Module,
        string NativeName,
        string NativeType,
        string Name,
        string TSPath,
        string? FunctionLiteralTsType,
        string ImportSpecifier);

    internal sealed class FExternalMetadata
    {
        public IReadOnlyList<FExternalTypeInfo> Types { get; }
        public IReadOnlyList<FExternalDelegateInfo> Delegates { get; }

        private FExternalMetadata(IReadOnlyList<FExternalTypeInfo> Types,
            IReadOnlyList<FExternalDelegateInfo> Delegates)
        {
            this.Types = Types;
            this.Delegates = Delegates;
        }

        public FExternalTypeInfo? FindType(string NativeName) =>
            Types.FirstOrDefault(Type => Type.NativeName == NativeName);

        public FExternalDelegateInfo? FindDelegate(string AliasSpelling, string NativeType, string ValueType) =>
            Delegates.FirstOrDefault(Delegate =>
                Delegate.NativeName == AliasSpelling ||
                Delegate.NativeName.EndsWith("::" + AliasSpelling, StringComparison.Ordinal) ||
                Delegate.NativeType == NativeType ||
                Delegate.NativeType == ValueType);

        internal sealed record MetaType(
            string NativeName,
            string Name,
            string TsPath,
            string Kind,
            string? ReadOnlyTsPath);

        internal sealed record MetaDelegate(
            string NativeName,
            string NativeType,
            string Name,
            string TsPath,
            string? FunctionLiteralTsType);

        internal sealed record MetaDocument(
            int Version,
            string Module,
            MetaType[] Types,
            MetaDelegate[] Delegates);

        internal static readonly JsonSerializerOptions JsonOptions = new()
        {
            PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
            PropertyNameCaseInsensitive = true,
            Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping,
            WriteIndented = true,
        };

        public static FExternalMetadata Load(IReadOnlyList<string> MetadataPaths,
            IReadOnlyDictionary<string, string> ImportSpecifiers)
        {
            var Types = new List<FExternalTypeInfo>();
            var Delegates = new List<FExternalDelegateInfo>();
            foreach (string Path in MetadataPaths)
            {
                string Text = File.ReadAllText(Path);
                MetaDocument? Document = JsonSerializer.Deserialize<MetaDocument>(Text, JsonOptions);
                if (Document == null || Document.Version != 1 || string.IsNullOrEmpty(Document.Module))
                    throw new InvalidOperationException($"invalid reflection metadata: {Path}");
                string Specifier = ImportSpecifiers.TryGetValue(Document.Module, out string? Mapped) && Mapped.Length > 0
                    ? Mapped
                    : $"./{Document.Module}.mjs";
                foreach (MetaType Type in Document.Types)
                {
                    Types.Add(new FExternalTypeInfo(Document.Module, Type.NativeName, Type.Name, Type.TsPath,
                        Type.Kind, Type.ReadOnlyTsPath, Specifier));
                }
                foreach (MetaDelegate Delegate in Document.Delegates)
                {
                    Delegates.Add(new FExternalDelegateInfo(Document.Module, Delegate.NativeName,
                        Delegate.NativeType, Delegate.Name, Delegate.TsPath, Delegate.FunctionLiteralTsType,
                        Specifier));
                }
            }
            return new FExternalMetadata(Types, Delegates);
        }
    }
}
