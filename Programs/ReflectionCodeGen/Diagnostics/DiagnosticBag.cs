namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>
    /// 生成期诊断的唯一收集器。扫描、校验和发射都只记录诊断，不直接写 Console；
    /// 输出时按文件、行、列和插入顺序排序，保证并行扫描下仍得到确定结果。
    /// </summary>
    internal sealed class DiagnosticBag
    {
        private readonly List<Diagnostic> ItemsInternal = [];

        public IReadOnlyList<Diagnostic> Items => ItemsInternal;

        public bool HasErrors => ItemsInternal.Any(Item => Item.Severity == DiagnosticSeverity.Error);

        public int ErrorCount => ItemsInternal.Count(Item => Item.Severity == DiagnosticSeverity.Error);

        public int WarningCount => ItemsInternal.Count(Item => Item.Severity == DiagnosticSeverity.Warning);

        public void Error(string Code, SourceLocation? Location, string Message) =>
            ItemsInternal.Add(new Diagnostic(DiagnosticSeverity.Error, Code, Location, Message));

        public void Warning(string Code, SourceLocation? Location, string Message) =>
            ItemsInternal.Add(new Diagnostic(DiagnosticSeverity.Warning, Code, Location, Message));

        public void Note(string Code, SourceLocation? Location, string Message) =>
            ItemsInternal.Add(new Diagnostic(DiagnosticSeverity.Note, Code, Location, Message));

        public void Add(Diagnostic Item) => ItemsInternal.Add(Item);

        public void AddRange(DiagnosticBag Other) => ItemsInternal.AddRange(Other.ItemsInternal);

        public void AddRange(IEnumerable<Diagnostic> Other) => ItemsInternal.AddRange(Other);

        /// <summary>按文件 ordinal、行、列、同位置插入顺序返回稳定排序后的诊断。</summary>
        public IReadOnlyList<Diagnostic> Sorted()
        {
            return ItemsInternal
                .Select((Item, Index) => (Item, Index))
                .OrderBy(Entry => Entry.Item.Location?.File ?? "", StringComparer.Ordinal)
                .ThenBy(Entry => Entry.Item.Location?.Line ?? 0)
                .ThenBy(Entry => Entry.Item.Location?.Column ?? 0)
                .ThenBy(Entry => Entry.Index)
                .Select(Entry => Entry.Item)
                .ToArray();
        }

        public void WriteTo(TextWriter Writer)
        {
            foreach (Diagnostic Item in Sorted())
            {
                Writer.WriteLine(Item.Format());
            }
        }
    }
}
