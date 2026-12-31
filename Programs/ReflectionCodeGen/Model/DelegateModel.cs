namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>委托声明的预留 IR 节点；Stage 1 只保留结构，Stage 2 再填充。</summary>
    internal sealed record FDelegateModel(
        string Name,
        string Kind,
        string Signature,
        bool Multicast,
        bool EventOnly,
        string Origin);
}
