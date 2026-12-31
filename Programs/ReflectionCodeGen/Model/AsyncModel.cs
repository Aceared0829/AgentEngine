namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>异步/跨线程声明的预留 IR 节点；Stage 1 不解析、不发射。</summary>
    internal sealed record FAsyncOptions(bool IsAsync = false, bool ThreadSafe = false);
}
