using System.Text.RegularExpressions;

namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>紧邻标记的文档。Description 在第一个 @param 处截断，与 Parse 相同。</summary>
    internal sealed record FDocComment(string Description, IReadOnlyList<FDocParameter> Parameters);

    /// <summary>单个 @param。说明含后续续行，边缘空白按函数说明同样裁剪。</summary>
    internal sealed record FDocParameter(string Name, string Description);

    /// <summary>从标记前的源码提取紧邻的文档正文；只负责注释，不接触语法树或业务校验。</summary>
    internal static class DocCommentParser
    {
        private static readonly Regex ParameterLineRegex = new(
            @"^\s*@param(?:\s*\[[^\]]*\])?(?:\s+(\S+))?(?:\s+(.*))?$",
            RegexOptions.IgnoreCase | RegexOptions.CultureInvariant | RegexOptions.Compiled);

        private static readonly Regex TagLineRegex = new(
            @"^\s*@",
            RegexOptions.CultureInvariant | RegexOptions.Compiled);

        /// <summary>保留紧邻标记的文档正文。首个参数标签及后续说明只供源码阅读。</summary>
        public static string Parse(string Prefix)
        {
            return FormatDescription(ExtractNormalizedLines(Prefix));
        }

        /// <summary>函数说明与 Parse 逐字相同，并另外提取全部 @param 及其续行。参数正文不拼回 Description。</summary>
        public static FDocComment ParseDetailed(string Prefix)
        {
            IReadOnlyList<string> Lines = ExtractNormalizedLines(Prefix);
            return new FDocComment(FormatDescription(Lines), ExtractParameters(Lines));
        }

        private static string FormatDescription(IReadOnlyList<string> Lines)
        {
            return string.Join("\n", Lines.TakeWhile(Line =>
                !Regex.IsMatch(Line, @"^\s*@param\b", RegexOptions.IgnoreCase))).Trim();
        }

        private static IReadOnlyList<FDocParameter> ExtractParameters(IReadOnlyList<string> Lines)
        {
            var Parameters = new List<FDocParameter>();
            for (int Index = 0; Index < Lines.Count; ++Index)
            {
                var Match = ParameterLineRegex.Match(Lines[Index]);
                if (!Match.Success || Match.Groups[1].Length == 0)
                    continue;
                var Description = new List<string>();
                if (Match.Groups[2].Success && Match.Groups[2].Value.Length > 0)
                    Description.Add(Match.Groups[2].Value);
                int Next = Index + 1;
                for (; Next < Lines.Count && !TagLineRegex.IsMatch(Lines[Next]); ++Next)
                    Description.Add(Lines[Next]);
                Parameters.Add(new FDocParameter(Match.Groups[1].Value, string.Join("\n", Description).Trim()));
                Index = Next - 1;
            }
            return Parameters;
        }

        private static IReadOnlyList<string> ExtractNormalizedLines(string Prefix)
        {
            var Trailing = new List<(bool bLine, bool bDoc, string Text)>();
            int Index = 0;
            int Newlines = 0;
            while (Index < Prefix.Length)
            {
                char Character = Prefix[Index];
                if (char.IsWhiteSpace(Character))
                {
                    if (Character == '\n')
                        ++Newlines;
                    ++Index;
                    continue;
                }
                if (Character == '/' && Index + 1 < Prefix.Length)
                {
                    char Next = Prefix[Index + 1];
                    if (Next == '/')
                    {
                        int End = Prefix.IndexOf('\n', Index + 2);
                        if (End < 0)
                            End = Prefix.Length;
                        string Text = Prefix[Index..End].TrimEnd('\r');
                        if (Text.StartsWith("///", StringComparison.Ordinal) &&
                            IsAtLineStart(Prefix, Index))
                        {
                            if (Trailing.Count > 0 && Trailing[^1].bLine && Newlines > 1)
                                Trailing.Clear();
                            Trailing.Add((true, true, Text));
                        }
                        else
                            Trailing.Clear();
                        Newlines = 0;
                        Index = End;
                        continue;
                    }
                    if (Next == '*')
                    {
                        int End = Prefix.IndexOf("*/", Index + 2, StringComparison.Ordinal);
                        if (End < 0)
                        {
                            Trailing.Clear();
                            break;
                        }
                        string Text = Prefix[Index..(End + 2)];
                        Trailing.Add((false, Text.StartsWith("/**", StringComparison.Ordinal), Text));
                        Newlines = 0;
                        Index = End + 2;
                        continue;
                    }
                }
                if (TrySkipLiteral(Prefix, ref Index))
                {
                    Trailing.Clear();
                    Newlines = 0;
                    continue;
                }
                // Any non-whitespace token between a comment and the marker breaks adjacency.
                Trailing.Clear();
                Newlines = 0;
                ++Index;
            }

            if (Trailing.Count == 0)
                return [];
            if (!Trailing[^1].bLine)
            {
                var Last = Trailing[^1];
                return NormalizeBlock(Last.Text, Last.bDoc);
            }

            var Lines = new List<string>();
            for (int IndexInTrailing = Trailing.Count - 1;
                 IndexInTrailing >= 0 && Trailing[IndexInTrailing].bLine && Trailing[IndexInTrailing].bDoc;
                 --IndexInTrailing)
                Lines.Add(Regex.Replace(Trailing[IndexInTrailing].Text, @"^/// ?", ""));
            Lines.Reverse();
            return Lines;
        }

        private static IReadOnlyList<string> NormalizeBlock(string Comment, bool bDoc)
        {
            int BodyStart = bDoc ? 3 : 2;
            int BodyEnd = Comment.Length - 2;
            if (BodyEnd <= BodyStart)
                return [];
            return Comment[BodyStart..BodyEnd].Split('\n')
                .Select(Line => Regex.Replace(Line.TrimEnd(), @"^\s*\* ?", ""))
                .ToArray();
        }

        private static bool IsAtLineStart(string Source, int Index)
        {
            for (int Position = Index - 1; Position >= 0 && Source[Position] != '\n'; --Position)
                if (!char.IsWhiteSpace(Source[Position]))
                    return false;
            return true;
        }

        private static bool IsDigitSeparator(string Source, int Index)
        {
            if (Index <= 0 || Source[Index] != '\'')
                return false;
            int Start = Index - 1;
            while (Start >= 0 && (char.IsLetterOrDigit(Source[Start]) || Source[Start] is '_' or '\'' or '.'))
                --Start;
            string Token = Source[(Start + 1)..Index];
            if (Token.Length == 0 || Token is "u8" or "u" or "U" or "L")
                return false;
            bool bNumericStart = char.IsDigit(Token[0]) ||
                                 (Token[0] == '.' && Token.Length > 1 && char.IsDigit(Token[1]));
            if (!bNumericStart)
                return false;
            return Token.All(Character => char.IsLetterOrDigit(Character) || Character is '_' or '\'' or '.');
        }

        private static bool TrySkipLiteral(string Source, ref int Index)
        {
            int Start = Index;
            if (Source[Start] == '\'' && IsDigitSeparator(Source, Start))
                return false;
            if (Source[Start] == '"' || Source[Start] == '\'')
            {
                char Quote = Source[Start++];
                while (Start < Source.Length)
                {
                    if (Source[Start] == '\\')
                    {
                        Start += 2;
                        continue;
                    }
                    if (Source[Start++] == Quote)
                        break;
                }
                Index = Math.Min(Start, Source.Length);
                return true;
            }

            int Raw = Start;
            if (Raw > 0 && (char.IsLetterOrDigit(Source[Raw - 1]) || Source[Raw - 1] == '_'))
                return false;
            if (Source.AsSpan(Raw).StartsWith("u8R\"", StringComparison.Ordinal))
                Raw += 2;
            else if (Raw + 1 < Source.Length && Source[Raw] is 'u' or 'U' or 'L' && Source[Raw + 1] == 'R')
                Raw += 1;
            if (Raw + 1 >= Source.Length || Source[Raw] != 'R' || Source[Raw + 1] != '"')
                return false;
            int DelimiterStart = Raw + 2;
            int Open = Source.IndexOf('(', DelimiterStart);
            if (Open < 0)
                return false;
            string Delimiter = Source[DelimiterStart..Open];
            string Closing = ")" + Delimiter + "\"";
            int End = Source.IndexOf(Closing, Open + 1, StringComparison.Ordinal);
            Index = End < 0 ? Source.Length : End + Closing.Length;
            return true;
        }
    }
}
