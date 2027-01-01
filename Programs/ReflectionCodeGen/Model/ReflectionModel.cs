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
        [property: System.Text.Json.Serialization.JsonIgnore] ImmutableArray<string> NativeParameters,
        [property: System.Text.Json.Serialization.JsonIgnore] string ReturnType,
        [property: System.Text.Json.Serialization.JsonIgnore] ImmutableArray<FParameter> ParameterInfo,
        [property: System.Text.Json.Serialization.JsonIgnore] FResult ResultInfo,
        [property: System.Text.Json.Serialization.JsonIgnore] string? HelperName = null,
        [property: System.Text.Json.Serialization.JsonIgnore] string? OwnerType = null,
        [property: System.Text.Json.Serialization.JsonIgnore] bool bInstance = false,
        [property: System.Text.Json.Serialization.JsonIgnore] string? PointerType = null);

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
        ImmutableArray<(string Name, string Type, bool bReadOnly, string Description)> Properties,
        ImmutableArray<FMethod> Methods,
        ImmutableArray<FConstructor> Constructors,
        ImmutableArray<(string Name, string Value)> Values,
        string Origin = "",
        bool IsInterface = false);

}
