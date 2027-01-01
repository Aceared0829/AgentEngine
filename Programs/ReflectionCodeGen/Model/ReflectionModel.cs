using System.Collections.Immutable;
using System.Text.Json.Serialization;
using ClangSharp.Interop;

namespace AgentEngine.ReflectionCodeGen
{
    internal enum FValueKind { String, Boolean, Integer, Number, Enum, Object }

    internal enum FFloatFormat { Binary64, Extended80, Binary128 }

    internal sealed record FParameter(string Name, string NativeType, string? ObjectType,
                                      FValueKind Kind, ImmutableArray<string> EnumValues, string? DefaultValue = null,
                                      CXTypeKind NativeKind = default, int TypeSize = 0,
                                      FFloatFormat FloatFormat = FFloatFormat.Binary64);

    internal sealed record FResult(string NativeType, FValueKind Kind, ImmutableArray<string> EnumValues, bool bReturnsVoid);

    /// <summary>具名枚举项，替代无法被 System.Text.Json 往返的 ValueTuple。</summary>
    internal sealed record FEnumValue(string Name, string Value);

    /// <summary>反射字段的具名描述；缓存序列化必须保留全部字段。</summary>
    internal sealed record FReflectedProperty(string Name, string Type, bool bReadOnly, string Description);

    /// <summary>描述 CLI 命令的来源、参数顺序、原生对象类型和返回约定。</summary>
    internal sealed record FCommand(
        string Category,
        string Name,
        string Function,
        string Description,
        ImmutableArray<string> Parameters,
        string Origin,
        [property: System.Text.Json.Serialization.JsonPropertyName("ReturnsVoid")] bool bReturnsVoid,
        ImmutableArray<string?> Objects,
        ImmutableArray<string> NativeParameters,
        string ReturnType,
        ImmutableArray<FParameter> ParameterInfo,
        FResult ResultInfo,
        string? HelperName = null,
        string? OwnerType = null,
        bool bInstance = false,
        string? PointerType = null);

    /// <summary>展示签名保留源码拼写，重载绑定另存编译器解析出的完整成员指针类型。</summary>
    internal sealed record FMethod(string Name, string Type, string? PointerType, bool bStatic, int Defaults, ImmutableArray<string> DefaultValues, int Arity, string Description);

    /// <summary>构造函数没有成员指针，按参数类型生成具体类型的工厂。</summary>
    internal sealed record FConstructor(string Signature, ImmutableArray<string> Parameters, int Defaults, ImmutableArray<string> DefaultValues);

    /// <summary>只保留托管数据，翻译单元释放后生成器仍可使用这些描述。</summary>
    internal sealed record FReflectedType(
        string Name,
        string Kind,
        uint BodyLine,
        ImmutableArray<string> Bases,
        ImmutableArray<FReflectedProperty> Properties,
        ImmutableArray<FMethod> Methods,
        ImmutableArray<FConstructor> Constructors,
        ImmutableArray<FEnumValue> Values,
        string Origin = "",
        bool IsInterface = false);

}
