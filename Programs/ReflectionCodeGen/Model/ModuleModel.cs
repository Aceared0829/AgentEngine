namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>一个生成目标的根模型；校验和发射只读这里，不接触 libclang 游标。</summary>
    internal sealed record FModule(
        string Name,
        IReadOnlyList<string> Headers,
        IReadOnlyList<FCommand> Commands,
        IReadOnlyList<FReflectedType> Types,
        FSTypeScriptModule TypeScript,
        IReadOnlyList<FDelegateModel> Delegates,
        FAsyncOptions Async);
}
