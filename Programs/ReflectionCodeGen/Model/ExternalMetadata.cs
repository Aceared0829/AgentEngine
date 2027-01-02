using System.Text.Encodings.Web;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>外部类型引用所需的模块命名空间别名导入。</summary>
    internal sealed record FExternalImport(string Module, string Specifier);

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
        string ImportSpecifier)
    {
        public bool Multicast => NativeType.Contains("TMulticastDelegate<", StringComparison.Ordinal);
    }

    internal sealed class FExternalMetadata
    {
        public IReadOnlyList<FExternalTypeInfo> Types { get; }
        public IReadOnlyList<FExternalDelegateInfo> Delegates { get; }
        public IReadOnlyList<MetaCliType> CliTypes { get; }
        private readonly IReadOnlyDictionary<string, string> ModuleSpecifiers;

        private FExternalMetadata(IReadOnlyList<FExternalTypeInfo> Types,
            IReadOnlyList<FExternalDelegateInfo> Delegates,
            IReadOnlyList<MetaCliType> CliTypes,
            IReadOnlyDictionary<string, string> ModuleSpecifiers)
        {
            this.Types = Types;
            this.Delegates = Delegates;
            this.CliTypes = CliTypes;
            this.ModuleSpecifiers = ModuleSpecifiers;
        }

        public bool HasCliType(string NativeName, string Kind) =>
            CliTypes.Any(Type => Type.NativeName == NativeName && Type.Kind == Kind);

        public FExternalTypeInfo? FindType(string NativeName) =>
            Types.FirstOrDefault(Type => Type.NativeName == NativeName);

        public string? FindModuleSpecifier(string Module) =>
            ModuleSpecifiers.TryGetValue(Module, out string? Specifier) ? Specifier : null;

        /// <summary>
        /// 收集类型表达式中引用的所有已加载上游模块别名；functionLiteralTsType 中的跨模块类型
        /// 需要与委托自身模块一起导入。
        /// </summary>
        public FExternalImport[] ImportsForExpression(string Expression, string? PrimaryModule = null,
            string? PrimarySpecifier = null)
        {
            var Modules = new SortedSet<string>(StringComparer.Ordinal);
            foreach (Match Match in Regex.Matches(Expression,
                @"(?<![A-Za-z0-9_$.])([A-Za-z_][A-Za-z0-9_]*)[.]"))
            {
                string Name = Match.Groups[1].Value;
                if (ModuleSpecifiers.ContainsKey(Name))
                    Modules.Add(Name);
            }
            if (!string.IsNullOrEmpty(PrimaryModule) && !string.IsNullOrEmpty(PrimarySpecifier))
                Modules.Add(PrimaryModule);
            var Result = new List<FExternalImport>();
            foreach (string Module in Modules)
            {
                string? Specifier = !string.IsNullOrEmpty(PrimaryModule) && Module == PrimaryModule &&
                    !string.IsNullOrEmpty(PrimarySpecifier)
                    ? PrimarySpecifier
                    : FindModuleSpecifier(Module);
                if (!string.IsNullOrEmpty(Specifier))
                    Result.Add(new FExternalImport(Module, Specifier));
            }
            return [.. Result];
        }

        public FExternalDelegateInfo? FindDelegate(string AliasSpelling, string NativeType, string ValueType) =>
            FindDelegate(null, AliasSpelling, NativeType, ValueType);

        /// <summary>
        /// 精确别名优先；未限定拼写才允许命名空间边界后缀匹配，规范类型只作为唯一的兜底匹配。
        /// </summary>
        public FExternalDelegateInfo? FindDelegate(string? QualifiedAlias, string AliasSpelling,
            string NativeType, string ValueType)
        {
            if (!string.IsNullOrEmpty(QualifiedAlias))
            {
                var Qualified = Delegates.Where(Delegate => Delegate.NativeName == QualifiedAlias).ToArray();
                if (Qualified.Length == 1)
                    return Qualified[0];
                if (Qualified.Length > 1)
                    return null;
            }
            if (!string.IsNullOrEmpty(AliasSpelling))
            {
                var Exact = Delegates.Where(Delegate => Delegate.NativeName == AliasSpelling).ToArray();
                if (Exact.Length == 1)
                    return Exact[0];
                if (Exact.Length > 1)
                    return null;
                if (!AliasSpelling.Contains("::", StringComparison.Ordinal))
                {
                    var Suffix = Delegates.Where(Delegate =>
                        Delegate.NativeName.EndsWith("::" + AliasSpelling, StringComparison.Ordinal)).ToArray();
                    if (Suffix.Length == 1)
                        return Suffix[0];
                    if (Suffix.Length > 1)
                        return null;
                }
            }
            var Canonical = Delegates.Where(Delegate =>
                Delegate.NativeType == NativeType || Delegate.NativeType == ValueType).ToArray();
            return Canonical.Length == 1 ? Canonical[0] : null;
        }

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

        internal sealed record MetaCliType(string NativeName, string Kind);

        internal sealed record MetaDocument(
            int Version,
            string Module,
            MetaType[] Types,
            MetaDelegate[] Delegates,
            MetaCliType[]? CliTypes = null);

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
            var CliTypes = new List<MetaCliType>();
            var Specifiers = new Dictionary<string, string>(StringComparer.Ordinal);
            foreach (string Path in MetadataPaths)
            {
                string Text = File.ReadAllText(Path);
                MetaDocument? Document = JsonSerializer.Deserialize<MetaDocument>(Text, JsonOptions);
                if (Document == null || Document.Version != 1 || string.IsNullOrEmpty(Document.Module))
                    throw new InvalidOperationException($"invalid reflection metadata: {Path}");
                string Specifier = ImportSpecifiers.TryGetValue(Document.Module, out string? Mapped) && Mapped.Length > 0
                    ? Mapped
                    : $"./{Document.Module}.mjs";
                Specifiers.TryAdd(Document.Module, Specifier);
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
                if (Document.CliTypes != null)
                    CliTypes.AddRange(Document.CliTypes);
            }
            return new FExternalMetadata(Types, Delegates, CliTypes, Specifiers);
        }
    }
}
