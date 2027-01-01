using System.Text.Json;
using System.Text.RegularExpressions;

namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>
    /// 宏参数的分词与选项语法。TS/CLI 的业务规则在 Validation 中判断；
    /// 这里只识别已知选项、拆分值和报告语法/重复错误。
    /// </summary>
    internal static class MacroAttributeParser
    {
        private static readonly Regex TSIdentifier = new(@"^[A-Za-z_$][A-Za-z0-9_$]*$", RegexOptions.Compiled);

        private static readonly HashSet<string> TSReserved = new(StringComparer.Ordinal)
        {
            "break", "case", "catch", "class", "const", "continue", "debugger", "default", "delete", "do", "else",
            "enum", "export", "extends", "false", "finally", "for", "function", "if", "import", "in", "instanceof",
            "new", "null", "return", "super", "switch", "this", "throw", "true", "try", "typeof", "var", "void",
            "while", "with", "implements", "interface", "let", "package", "private", "protected", "public", "static", "yield",
            "await", "eval", "arguments"
        };

        public static bool IsTSIdentifier(string? Name) =>
            Name != null && TSIdentifier.IsMatch(Name) && !TSReserved.Contains(Name);

        /// <summary>按引号和括号切分宏选项，允许默认字符串中包含逗号。</summary>
        public static string[]? SplitOptions(string Content)
        {
            var Options = new List<string>();
            int Start = 0, Depth = 0;
            bool bQuoted = false, bEscaped = false;
            for (int Index = 0; Index < Content.Length; ++Index)
            {
                char Character = Content[Index];
                if (bQuoted)
                {
                    if (bEscaped)
                        bEscaped = false;
                    else if (Character == '\\')
                        bEscaped = true;
                    else if (Character == '"')
                        bQuoted = false;
                    continue;
                }
                if (Character == '"')
                    bQuoted = true;
                else if (Character == '(')
                    ++Depth;
                else if (Character == ')')
                    --Depth;
                else if (Character == ',' && Depth == 0)
                {
                    Options.Add(Content[Start..Index].Trim());
                    Start = Index + 1;
                }
            }
            if (bQuoted || Depth != 0)
                return null;
            Options.Add(Content[Start..].Trim());
            return Options.ToArray();
        }

        public static FAnnotationOptions? Parse(string Annotation, string Content, DiagnosticBag Diagnostics,
            SourceLocation Location)
        {
            string[] Options = Content.Length == 0 ? [] : SplitOptions(Content) ?? [];
            if (Content.Length > 0 && Options.Length == 0)
                return Fail(Diagnostics, Location, DiagnosticCodes.MalformedAnnotationOptions,
                    $"malformed {Annotation} options '{Content}'");

            bool bExport = false, bReadOnly = false, bReadWrite = false, bLegacyReadOnly = false;
            bool bSubclassable = false, bOverride = false, bCLI = false, bEvent = false, bAsync = false, bThreadSafe = false;
            string? TSName = null;
            var CliOptions = new List<string>();
            var Seen = new HashSet<string>(StringComparer.Ordinal);
            foreach (string Raw in Options)
            {
                string Option = Raw.Trim();
                if (Option.Length == 0)
                    return Fail(Diagnostics, Location, DiagnosticCodes.MalformedAnnotationOptions,
                        $"empty {Annotation} option");
                if (!Seen.Add(Option))
                    return Fail(Diagnostics, Location, DiagnosticCodes.DuplicateAnnotationOption,
                        $"duplicate {Annotation} option '{Option}'");

                if (Option == "TSExport")
                {
                    if (Annotation is not ("AGENT_ENUM" or "AGENT_STRUCT" or "AGENT_CLASS" or "AGENT_INTERFACE" or
                        "AGENT_PROPERTY" or "AGENT_FUNCTION" or "AGENT_CONSTRUCTOR" or "AGENT_DELEGATE"))
                        return Fail(Diagnostics, Location, DiagnosticCodes.InvalidTypeScriptOption,
                            $"TSExport is not valid on {Annotation}");
                    bExport = true;
                }
                else if (Option is "TSReadOnly" or "TSReadWrite")
                {
                    if (Annotation != "AGENT_PROPERTY")
                        return Fail(Diagnostics, Location, DiagnosticCodes.InvalidTypeScriptOption,
                            $"{Option} is only valid on AGENT_PROPERTY");
                    bReadOnly |= Option == "TSReadOnly";
                    bReadWrite |= Option == "TSReadWrite";
                }
                else if (Option == "ReadOnly")
                {
                    if (Annotation != "AGENT_PROPERTY")
                        return Fail(Diagnostics, Location, DiagnosticCodes.InvalidTypeScriptOption,
                            "legacy ReadOnly is only valid on AGENT_PROPERTY");
                    bLegacyReadOnly = true;
                }
                else if (Option == "TSAsync")
                {
                    if (Annotation != "AGENT_FUNCTION")
                        return Fail(Diagnostics, Location, DiagnosticCodes.InvalidTypeScriptOption,
                            "TSAsync is only valid on AGENT_FUNCTION");
                    bAsync = true;
                }
                else if (Option == "TSThreadSafe")
                {
                    if (Annotation is not ("AGENT_FUNCTION" or "AGENT_DELEGATE"))
                        return Fail(Diagnostics, Location, DiagnosticCodes.InvalidTypeScriptOption,
                            "TSThreadSafe is only valid on AGENT_FUNCTION or AGENT_DELEGATE");
                    bThreadSafe = true;
                }
                else if (Option == "TSEvent")
                {
                    if (Annotation is not ("AGENT_DELEGATE" or "AGENT_PROPERTY"))
                        return Fail(Diagnostics, Location, DiagnosticCodes.InvalidTypeScriptOption,
                            "TSEvent is only valid on AGENT_DELEGATE or AGENT_PROPERTY");
                    bEvent = true;
                }
                else if (Option == "TSSubclassable")
                {
                    if (Annotation != "AGENT_CLASS")
                        return Fail(Diagnostics, Location, DiagnosticCodes.InvalidTypeScriptOption,
                            "TSSubclassable is only valid on AGENT_CLASS");
                    bSubclassable = true;
                }
                else if (Option == "TSOverride")
                {
                    if (Annotation != "AGENT_FUNCTION")
                        return Fail(Diagnostics, Location, DiagnosticCodes.InvalidTypeScriptOption,
                            "TSOverride is only valid on AGENT_FUNCTION");
                    bOverride = true;
                }
                else if (Option.StartsWith("TSName", StringComparison.Ordinal))
                {
                    if (Annotation is not ("AGENT_ENUM" or "AGENT_STRUCT" or "AGENT_CLASS" or "AGENT_INTERFACE" or
                        "AGENT_PROPERTY" or "AGENT_FUNCTION" or "AGENT_DELEGATE"))
                        return Fail(Diagnostics, Location, DiagnosticCodes.InvalidTypeScriptOption,
                            $"TSName is not valid on {Annotation}");
                    if (TSName != null)
                        return Fail(Diagnostics, Location, DiagnosticCodes.DuplicateAnnotationOption,
                            "duplicate TSName option");
                    var Match = Regex.Match(Option, """^TSName\s*=\s*("(?:[^"\\]|\\.)*")$""");
                    if (!Match.Success)
                        return Fail(Diagnostics, Location, DiagnosticCodes.InvalidTypeScriptOption,
                            $"invalid TSName option '{Option}'");
                    TSName = JsonSerializer.Deserialize<string>(Match.Groups[1].Value);
                    if (!IsTSIdentifier(TSName))
                        return Fail(Diagnostics, Location, DiagnosticCodes.InvalidTypeScriptIdentifier,
                            $"invalid TypeScript identifier '{TSName}'");
                }
                else if (Option == "CLIImport")
                {
                    if (Annotation != "AGENT_FUNCTION")
                        return Fail(Diagnostics, Location, DiagnosticCodes.InvalidCliOption,
                            "CLIImport is only valid on AGENT_FUNCTION");
                    bCLI = true;
                }
                else if (Regex.IsMatch(Option, @"^CLI(?:Category|Name|Receiver)\s*=") ||
                    Option.StartsWith("CLIDefault(", StringComparison.Ordinal))
                {
                    if (Annotation != "AGENT_FUNCTION")
                        return Fail(Diagnostics, Location, DiagnosticCodes.InvalidCliOption,
                            $"{Option} is only valid on AGENT_FUNCTION");
                    CliOptions.Add(Option);
                }
                else
                {
                    return Fail(Diagnostics, Location, DiagnosticCodes.UnknownAnnotationOption,
                        $"invalid {Annotation} option '{Option}'");
                }
            }

            if ((bReadOnly && bReadWrite) || (bLegacyReadOnly && (bReadOnly || bReadWrite)))
                return Fail(Diagnostics, Location, DiagnosticCodes.InvalidTypeScriptOption,
                    "TSReadOnly and TSReadWrite are mutually exclusive");
            if (bEvent && bReadWrite)
                return Fail(Diagnostics, Location, DiagnosticCodes.InvalidTypeScriptOption,
                    "TSEvent cannot be combined with TSReadWrite");
            if ((bReadOnly || bReadWrite || bSubclassable || bOverride || bEvent || bAsync || bThreadSafe ||
                 TSName != null) && !bExport)
                return Fail(Diagnostics, Location, DiagnosticCodes.InvalidTypeScriptOption,
                    "TypeScript options require TSExport");
            if (Annotation == "AGENT_PROPERTY" && bExport && !bReadOnly && !bReadWrite && !bEvent)
                return Fail(Diagnostics, Location, DiagnosticCodes.InvalidTypeScriptOption,
                    "TS property requires TSReadOnly, TSReadWrite, or TSEvent");
            if (CliOptions.Count > 0 && !bCLI)
                return Fail(Diagnostics, Location, DiagnosticCodes.InvalidCliOption,
                    "CLI options require CLIImport");
            return new(bExport, bReadOnly, bReadWrite, bLegacyReadOnly, bSubclassable, bOverride,
                TSName, bCLI, [.. CliOptions], bEvent, bAsync, bThreadSafe);
        }

        private static FAnnotationOptions? Fail(DiagnosticBag Diagnostics, SourceLocation Location,
            string Code, string Message)
        {
            Diagnostics.Error(Code, Location, Message);
            return null;
        }
    }
}
