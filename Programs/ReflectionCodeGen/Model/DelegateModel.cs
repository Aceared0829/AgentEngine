using System.Collections.Immutable;

namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>
    /// 一个 AGENT_DELEGATE 别名：同时保留 C++ 原生类型、TS 路径和已映射的函数签名。
    /// NativeType 是底层 TDelegate/TMulticastDelegate 的规范拼写，AliasType 是别名限定名。
    /// </summary>
    internal sealed record FDelegateModel(
        string NativeName,
        string Name,
        string TSPath,
        string NativeType,
        string AliasType,
        bool Multicast,
        bool EventOnly,
        FSType ReturnType,
        ImmutableArray<FSTSParameter> Parameters,
        string Description,
        string Origin)
    {
        public bool ThreadSafe { get; init; }
    }
}
