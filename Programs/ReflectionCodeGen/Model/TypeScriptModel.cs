using System.Collections.Immutable;
namespace AgentEngine.ReflectionCodeGen
{
    internal enum FTSTypeKind { Void, Boolean, Integer, Number, String, Enum, Struct, Class, Optional, Sequence, FixedArray, Map, Set, Delegate, Monostate, Variant, ByteBuffer, CancellationToken }

    internal enum AccessKind { Public, Protected, Private }

    internal enum ExceptionSpecKind { None, Noexcept, NoThrow, DynamicNone, Computed, Other }

    /// <summary>
    /// 翻译单元释放后仍可生成的类型签名。NativeType 保留 const/引用/指针约定；ValueType 是存储类型
    /// （容器/optional 类型、类指针的 pointee、unique_ptr 的 unique_ptr 类型）。复合类型的子类型递归保留。
    /// </summary>
    internal sealed record FSType(
        FTSTypeKind Kind,
        string NativeType,
        string ValueType,
        string TSType,
        bool IsReference,
        bool IsPointer,
        bool ReadOnly,
        int BitSize,
        string? NativeName = null,
        string[]? EnumValues = null,
        bool Expected = false,
        FSType? Element = null,
        FSType? Key = null,
        FSType? Value = null,
        int FixedSize = 0,
        bool UniquePtr = false,
        bool FunctionLiteral = false,
        bool ByteView = false,
        FSType[]? Alternatives = null,
        bool External = false,
        string? ImportSpecifier = null,
        string? ExternalModule = null,
        FExternalImport[]? ExternalImports = null,
        bool Multicast = false,
        string? DelegateFunctionType = null);

    internal sealed record FSTSParameter(string Name, FSType Type, bool Optional);

    /// <summary>尚未被导出的纯虚方法签名，供 TypeScriptValidator 检查 TSOverride 完整性。</summary>
    internal sealed record FSTSPureVirtual(string Key, string Name);

    internal sealed record FSTSProperty(
        string NativeName,
        string Name,
        string TSPath,
        string NativePath,
        FSType Type,
        bool ReadOnly,
        bool Static,
        string Description,
        string Origin,
        bool Constant = false)
    {
        public bool IsConst { get; init; }
        public bool EventOnly { get; init; }
    }

    internal sealed record FSTSMethod(
        string NativeName,
        string Name,
        string TSPath,
        string NativePath,
        string Signature,
        FSType ReturnType,
        ImmutableArray<FSTSParameter> Parameters,
        int Defaults,
        ImmutableArray<string> DefaultValues,
        bool Static,
        bool Override,
        string Description,
        string Origin,
        bool Const = false,
        bool PureVirtual = false,
        bool LValueQualified = false)
    {
        public bool IsVirtual { get; init; }
        public bool IsPureVirtual { get; init; }
        public bool IsFinal { get; init; }
        public bool IsVariadic { get; init; }
        public bool IsRValueQualified { get; init; }
        public bool IsVolatile { get; init; }
        public AccessKind Access { get; init; } = AccessKind.Public;
        public ExceptionSpecKind ExceptionSpec { get; init; }
        public string? ComputedNoexcept { get; init; }
        public bool DefaultsAreLiteral { get; init; } = true;
        public bool Async { get; init; }
        public bool ThreadSafe { get; init; }
    }

    internal sealed record FSTSConstructor(
        string Signature,
        ImmutableArray<FSTSParameter> Parameters,
        int Defaults,
        string Origin,
        ImmutableArray<string> DefaultValues,
        bool Protected)
    {
        public AccessKind Access { get; init; } = AccessKind.Public;
        public bool IsDeleted { get; init; }
        public bool IsVariadic { get; init; }
        public bool DefaultsAreLiteral { get; init; } = true;
    }

    internal sealed record FSTSStaticValue(
        string NativeName,
        string Name,
        string TSPath,
        string NativePath,
        string NativeOwner,
        FSType Type,
        bool ReadOnly,
        string Description,
        string Origin,
        bool Constant = false,
        string? OwnerTSPath = null)
    {
        public bool IsConst { get; init; }
        public bool EventOnly { get; init; }
    }

    internal sealed record FSTSType(
        string NativeName,
        string Name,
        string TSPath,
        string Kind,
        bool Subclassable,
        string Description,
        string Origin,
        ImmutableArray<FSTSProperty> Properties,
        ImmutableArray<FSTSMethod> Methods,
        ImmutableArray<FSTSConstructor> Constructors,
        ImmutableArray<FSTSStaticValue> StaticValues,
        ImmutableArray<FEnumValue> EnumValues)
    {
        public bool IsAggregate { get; init; }
        public bool HasDeletedDestructor { get; init; }
        public bool HasPrivateDestructor { get; init; }
        public bool IsFinal { get; init; }
        public bool IsAbstract { get; init; }
        public ImmutableArray<FSTSPureVirtual> PureVirtuals { get; init; } = [];
        public bool IsInterface { get; init; }
        public bool HasVirtualDestructor { get; init; }
        public string? BaseNativeName { get; init; }
        public string? BaseTSType { get; init; }
        public string? BaseImportSpecifier { get; init; }
        public string? BaseExternalModule { get; init; }

        internal IEnumerable<FSTSStaticValue> AllStaticValues =>
            StaticValues.Concat(Properties.Where(Property => Property.Static).Select(Property =>
                new FSTSStaticValue(Property.NativeName, Property.Name, Property.TSPath, Property.NativePath,
                    NativeName, Property.Type, Property.ReadOnly, Property.Description, Property.Origin, Property.Constant, TSPath)
                {
                    IsConst = Property.IsConst,
                    EventOnly = Property.EventOnly
                }));
    }

    internal sealed record FSTSFunction(
        string NativeName,
        string Name,
        string TSPath,
        string Signature,
        FSType ReturnType,
        ImmutableArray<FSTSParameter> Parameters,
        int Defaults,
        ImmutableArray<string> DefaultValues,
        bool StaticMethod,
        string? OwnerNativeName,
        string Description,
        string Origin,
        string? OwnerTSPath = null)
    {
        public bool IsVariadic { get; init; }
        public bool Override { get; init; }
        public bool DefaultsAreLiteral { get; init; } = true;
        public bool Async { get; init; }
        public bool ThreadSafe { get; init; }
    }

    /// <summary>前端构造不可变 FSTSType 的私有 builder；每次 Add 生成新模型。</summary>
    internal sealed class FSTSTypeBuilder
    {
        private FSTSType Current;

        public FSTSTypeBuilder(FSTSType Value)
        {
            Current = Value;
        }

        public void AddProperty(FSTSProperty Property) =>
            Current = Current with { Properties = [.. Current.Properties, Property] };

        public void AddMethod(FSTSMethod Method) =>
            Current = Current with { Methods = [.. Current.Methods, Method] };

        public void AddConstructor(FSTSConstructor Constructor) =>
            Current = Current with { Constructors = [.. Current.Constructors, Constructor] };

        public FSTSType Build() => Current;
    }

    /// <summary>纯内存校验与扫描器共享的签名规范化；保证 PureVirtuals 键与导出方法可比较。</summary>
    internal static class FSTSSignatureKey
    {
        // 顶层 cv 不参与函数类型/虚覆盖匹配；引用与指针指向对象的 const/volatile 保留。
        public static string NormalizeSignatureType(string Type)
        {
            Type = System.Text.RegularExpressions.Regex.Replace(Type, @"\s+", " ").Trim();
            if (Type.EndsWith("&", StringComparison.Ordinal))
                return Type;
            int Star = Type.LastIndexOf('*');
            if (Star >= 0)
            {
                string Tail = Type[(Star + 1)..].Trim();
                if (Tail.Length == 0 || System.Text.RegularExpressions.Regex.IsMatch(Tail, @"^(?:(?:const|volatile)\s*)+$"))
                    return Type[..(Star + 1)].TrimEnd();
            }
            Type = System.Text.RegularExpressions.Regex.Replace(Type, @"^(?:(?:const|volatile)\s+)+", "");
            Type = System.Text.RegularExpressions.Regex.Replace(Type, @"(?:\s+(?:const|volatile))+$", "");
            return Type.Trim();
        }

        public static string MethodKey(FSTSMethod Method) =>
            string.Join("|", new[] { Method.NativeName }
                .Concat(Method.Parameters.Select(Parameter => NormalizeSignatureType(Parameter.Type.NativeType)))
                .Concat(new[] { Method.Const ? "const" : "", Method.LValueQualified ? "&" : "" }));
    }

    /// <summary>一个目标模块的 TS 导出描述；不包含原生游标。</summary>
    internal sealed record FSTypeScriptModule(
        ImmutableArray<FSTSType> Types,
        ImmutableArray<FSTSFunction> Functions,
        ImmutableArray<FSTSStaticValue> StaticValues)
    {
        public ImmutableArray<FDelegateModel> Delegates { get; init; } = [];
    }
}
