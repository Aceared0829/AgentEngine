using ClangSharp.Interop;

namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>一个宏调用的校验结果；CLI 选项原样留给既有 CLI 扫描路径。</summary>
    internal sealed record FAnnotationOptions(
        bool TSExport,
        bool TSReadOnly,
        bool TSReadWrite,
        bool TSLegacyReadOnly,
        bool TSSubclassable,
        bool TSOverride,
        string? TSName,
        bool CLIImport,
        string[] CliOptions)
    {
        internal bool HasTypeScript => TSExport || TSReadOnly || TSReadWrite ||
            TSLegacyReadOnly || TSSubclassable || TSOverride || TSName != null;
    }

    internal enum FTSTypeKind { Void, Boolean, Integer, Number, String, Enum, Struct, Class, Optional, Sequence, FixedArray, Map, Set }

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
        bool UniquePtr = false);

    internal sealed record FSTSParameter(string Name, FSType Type, bool Optional);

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
        bool Constant = false);

    internal sealed record FSTSMethod(
        string NativeName,
        string Name,
        string TSPath,
        string NativePath,
        string Signature,
        FSType ReturnType,
        List<FSTSParameter> Parameters,
        int Defaults,
        string[] DefaultValues,
        bool Static,
        bool Override,
        string Description,
        string Origin,
        bool Const = false,
        bool PureVirtual = false,
        bool LValueQualified = false,
        bool Noexcept = false);

    internal sealed record FSTSConstructor(
        string Signature,
        List<FSTSParameter> Parameters,
        int Defaults,
        string Origin,
        string[] DefaultValues,
        bool Protected);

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
        string? OwnerTSPath = null);

    internal sealed record FSTSType(
        string NativeName,
        string Name,
        string TSPath,
        string Kind,
        bool Subclassable,
        string Description,
        string Origin,
        List<FSTSProperty> Properties,
        List<FSTSMethod> Methods,
        List<FSTSConstructor> Constructors,
        List<FSTSStaticValue> StaticValues,
        List<(string Name, string Value)> EnumValues)
    {
        internal IEnumerable<FSTSStaticValue> AllStaticValues =>
            StaticValues.Concat(Properties.Where(Property => Property.Static).Select(Property =>
                new FSTSStaticValue(Property.NativeName, Property.Name, Property.TSPath, Property.NativePath,
                    NativeName, Property.Type, Property.ReadOnly, Property.Description, Property.Origin, Property.Constant, TSPath)));
    }

    internal sealed record FSTSFunction(
        string NativeName,
        string Name,
        string TSPath,
        string Signature,
        FSType ReturnType,
        List<FSTSParameter> Parameters,
        int Defaults,
        string[] DefaultValues,
        bool StaticMethod,
        string? OwnerNativeName,
        string Description,
        string Origin,
        string? OwnerTSPath = null);

    /// <summary>一个目标模块的 TS 导出描述；不包含原生游标。</summary>
    internal sealed record FSTypeScriptModule(
        List<FSTSType> Types,
        List<FSTSFunction> Functions,
        List<FSTSStaticValue> StaticValues);
}
