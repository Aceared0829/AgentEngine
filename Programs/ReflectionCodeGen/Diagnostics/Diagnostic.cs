using System.Globalization;

namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>诊断严重级别；Error 阻止发布产物，Warning/Note 只提供信息。</summary>
    internal enum DiagnosticSeverity
    {
        Error,
        Warning,
        Note
    }

    /// <summary>源码位置。扫描期保留真实列号；只有 Origin 字符串的纯内存校验使用列 1。</summary>
    internal readonly record struct SourceLocation(string File, int Line, int Column)
    {
        /// <summary>从现有的 file:line 或 file:line:column 字符串解析位置，兼容带盘符的路径。</summary>
        public static SourceLocation FromOrigin(string Origin)
        {
            int Last = Origin.LastIndexOf(':');
            if (Last < 0)
            {
                return new(Origin, 0, 1);
            }

            int Previous = Last > 0 ? Origin.LastIndexOf(':', Last - 1) : -1;
            if (Previous > 0 &&
                int.TryParse(Origin[(Previous + 1)..Last], NumberStyles.None, CultureInfo.InvariantCulture, out int Line) &&
                int.TryParse(Origin[(Last + 1)..], NumberStyles.None, CultureInfo.InvariantCulture, out int Column))
            {
                return new(Origin[..Previous], Line, Column);
            }

            if (int.TryParse(Origin[(Last + 1)..], NumberStyles.None, CultureInfo.InvariantCulture, out Line))
            {
                return new(Origin[..Last], Line, 1);
            }

            return new(Origin, 0, 1);
        }

        public override string ToString() => $"{File}:{Line}:{Column}";
    }

    /// <summary>一条诊断；输出格式固定为 file:line:col: severity [AHTxxxx]: message。</summary>
    internal sealed record Diagnostic(DiagnosticSeverity Severity, string Code, SourceLocation? Location, string Message)
    {
        public string Format()
        {
            string SeverityText = Severity switch
            {
                DiagnosticSeverity.Error => "error",
                DiagnosticSeverity.Warning => "warning",
                _ => "note"
            };
            string Origin = Location is { } Value ? Value.ToString() : "AgentHeaderTool";
            return $"{Origin}: {SeverityText} [{Code}]: {Message}";
        }
    }
}
