namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>反射声明的纯内存校验器；不依赖 libclang，收集全部独立错误。</summary>
    internal static class ReflectionValidator
    {
        public static void Validate(IReadOnlyList<FReflectedType> Types, DiagnosticBag Diagnostics)
        {
            foreach (var Group in Types.GroupBy(Type => Type.Name, StringComparer.Ordinal))
            {
                if (Group.Count() > 1)
                {
                    var First = Group.First();
                    Diagnostics.Error(DiagnosticCodes.DuplicateReflectedType,
                        SourceLocation.FromOrigin(First.Origin),
                        $"duplicate reflected type '{Group.Key}'");
                }
            }
        }
    }
}
