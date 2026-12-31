using System.Globalization;
using System.Numerics;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using ClangSharp.Interop;
using static ClangSharp.Interop.CXCursorKind;
using static ClangSharp.Interop.CXChildVisitResult;
using static ClangSharp.Interop.CXTranslationUnit_Flags;

namespace AgentEngine.ReflectionCodeGen
{
    internal enum FValueKind { String, Boolean, Integer, Number, Enum, Object }

    internal enum FFloatFormat { Binary64, Extended80, Binary128 }

    internal sealed record FParameter(string Name, string NativeType, string? ObjectType,
                                      FValueKind Kind, string[] EnumValues, string? DefaultValue = null,
                                      CXTypeKind NativeKind = default, int TypeSize = 0,
                                      FFloatFormat FloatFormat = FFloatFormat.Binary64);

    internal sealed record FResult(string NativeType, FValueKind Kind, string[] EnumValues, bool bReturnsVoid);

    /// <summary>描述 CLI 命令的来源、参数顺序、原生对象类型和返回约定。</summary>
    internal sealed record FCommand(
        string Category,
        string Name,
        string Function,
        string Description,
        string[] Parameters,
        string Origin,
        [property: System.Text.Json.Serialization.JsonPropertyName("ReturnsVoid")] bool bReturnsVoid,
        string?[] Objects,
        [property: System.Text.Json.Serialization.JsonIgnore] string[] NativeParameters,
        [property: System.Text.Json.Serialization.JsonIgnore] string ReturnType,
        [property: System.Text.Json.Serialization.JsonIgnore] FParameter[] ParameterInfo,
        [property: System.Text.Json.Serialization.JsonIgnore] FResult ResultInfo,
        [property: System.Text.Json.Serialization.JsonIgnore] string? HelperName = null,
        [property: System.Text.Json.Serialization.JsonIgnore] string? OwnerType = null,
        [property: System.Text.Json.Serialization.JsonIgnore] bool bInstance = false,
        [property: System.Text.Json.Serialization.JsonIgnore] string? PointerType = null);

    /// <summary>从入口头文件提取显式标记的反射声明，按源码位置关联预处理记录与语法树。</summary>
    internal static partial class Scanner
    {
        // 访问原生游标必须在翻译单元释放前结束，失败时由调用方停止发布产物。
        private static T? Error<T>(string Message) where T : class
        {
            Console.Error.WriteLine($"AgentHeaderTool: {Message}");
            return null;
        }

        private static uint GetOffset(CXSourceLocation Location)
        {
            Location.GetFileLocation(out _, out _, out _, out uint Offset);
            return Offset;
        }

        /// <summary>保留紧邻标记的文档正文。首个参数标签及后续说明只供源码阅读。</summary>
        private static string GetDocumentation(string Prefix)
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
                        string Text = Prefix[Index..End];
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
                return "";
            if (!Trailing[^1].bLine)
            {
                var Last = Trailing[^1];
                return ExtractBlockDocumentation(Last.Text, Last.bDoc);
            }

            var Lines = new List<string>();
            for (int IndexInTrailing = Trailing.Count - 1;
                 IndexInTrailing >= 0 && Trailing[IndexInTrailing].bLine && Trailing[IndexInTrailing].bDoc;
                 --IndexInTrailing)
                Lines.Add(Regex.Replace(Trailing[IndexInTrailing].Text, @"^/// ?", ""));
            Lines.Reverse();
            return string.Join("\n", Lines.TakeWhile(Line =>
                !Regex.IsMatch(Line, @"^\s*@param\b", RegexOptions.IgnoreCase))).Trim();
        }

        private static string ExtractBlockDocumentation(string Comment, bool bDoc)
        {
            int BodyStart = bDoc ? 3 : 2;
            int BodyEnd = Comment.Length - 2;
            if (BodyEnd <= BodyStart)
                return "";
            var Lines = Comment[BodyStart..BodyEnd].Split('\n')
                .Select(Line => Regex.Replace(Line.TrimEnd(), @"^\s*\* ?", ""))
                .TakeWhile(Line => !Regex.IsMatch(Line, @"^\s*@param\b", RegexOptions.IgnoreCase));
            return string.Join("\n", Lines).Trim();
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

        private static string GetSpelling(CXString Value)
        {
            using (Value)
            {
                return Value.ToString();
            }
        }

        /// <summary>将类型别名解析为规范类型，并统一常见标准库的字符串类型拼写。</summary>
        private static string Canonical(CXType Native)
        {
            var Name = GetSpelling(clang.getCanonicalType(Native).Spelling);
            Name = Regex.Replace(Name, @"std::(__1|__cxx11)::", "std::");
            return Regex.Replace(Name, @"std::basic_string<char(?:, std::char_traits<char>, std::allocator<char>)?>", "std::string");
        }

        private static string StripValueQualifications(string Name)
        {
            Name = Name.Trim();
            if (Name.StartsWith("const ", StringComparison.Ordinal))
                Name = Name[6..].TrimStart();
            if (Name.EndsWith('&'))
                Name = Name[..^1].TrimEnd();
            return Name;
        }

        /// <summary>按引号和括号切分宏选项，允许默认字符串中包含逗号。</summary>
        private static string[]? SplitOptions(string Content)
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

        private static bool HasNonZeroMantissa(string Value)
        {
            string Mantissa = Value.Split('e', 'E')[0];
            return Mantissa.Any(Character => Character is >= '1' and <= '9');
        }

        private static unsafe string TargetTriple(string[] Flags, CXTranslationUnit Unit)
        {
            for (int Index = 0; Index < Flags.Length; ++Index)
            {
                string Flag = Flags[Index];
                if (Flag.StartsWith("--target=", StringComparison.Ordinal))
                    return Flag["--target=".Length..];
                if ((Flag == "--target" || Flag == "-target") && Index + 1 < Flags.Length)
                    return Flags[Index + 1];
            }

            CXTargetInfo Info = clang.getTranslationUnitTargetInfo(Unit);
            string Triple = GetSpelling(clang.TargetInfo_getTriple(Info));
            clang.TargetInfo_dispose(Info);
            return Triple;
        }

        private static FFloatFormat LongDoubleFormat(string NativeType, int TypeSize, string Triple, string[] Flags)
        {
            if (StripValueQualifications(NativeType) != "long double")
                return FFloatFormat.Binary64;
            FFloatFormat? Explicit = null;
            foreach (string Flag in Flags)
            {
                if (Flag == "-mlong-double-64")
                    Explicit = FFloatFormat.Binary64;
                else if (Flag == "-mlong-double-80")
                    Explicit = FFloatFormat.Extended80;
                else if (Flag == "-mlong-double-128")
                    Explicit = FFloatFormat.Binary128;
            }
            if (Explicit.HasValue)
                return Explicit.Value;
            if (TypeSize == 8)
                return FFloatFormat.Binary64;
            if (TypeSize != 16)
                return FFloatFormat.Binary64;
            string Target = Triple.ToLowerInvariant();
            if (Target.Contains("windows", StringComparison.Ordinal) || Target.Contains("msvc", StringComparison.Ordinal))
                return FFloatFormat.Binary64;
            if (Target.StartsWith("x86_64", StringComparison.Ordinal) ||
                Target.StartsWith("amd64", StringComparison.Ordinal) ||
                Target.StartsWith("i386", StringComparison.Ordinal) ||
                Target.StartsWith("i686", StringComparison.Ordinal))
                return FFloatFormat.Extended80;
            if (Target.StartsWith("aarch64", StringComparison.Ordinal) ||
                Target.StartsWith("arm64", StringComparison.Ordinal) ||
                Target.StartsWith("riscv64", StringComparison.Ordinal) ||
                Target.StartsWith("wasm", StringComparison.Ordinal))
                return FFloatFormat.Binary128;
            return FFloatFormat.Binary64;
        }

        private sealed record FloatLimits(BigInteger UnderNumerator, long UnderPower,
                                          BigInteger OverflowNumerator, long OverflowPower);

        private static readonly FloatLimits Binary64Limits = CreateFloatLimits(53, 1023, -1022);
        private static readonly FloatLimits Extended80Limits = CreateFloatLimits(64, 16383, -16382);
        private static readonly FloatLimits Binary128Limits = CreateFloatLimits(113, 16383, -16382);

        private static FloatLimits CreateFloatLimits(int Precision, int MaxExponent, int MinExponent)
        {
            var Overflow = PowerOfTwo((BigInteger.One << (Precision + 1)) - 1, MaxExponent - Precision);
            var Under = PowerOfTwo(BigInteger.One, MinExponent - Precision);
            return new FloatLimits(Under.Numerator, Under.Power, Overflow.Numerator, Overflow.Power);
        }

        private static (BigInteger Numerator, long Power) PowerOfTwo(BigInteger Factor, long Exponent)
        {
            if (Exponent >= 0)
                return (Factor << (int)Exponent, 0);
            int Negative = (int)(-Exponent);
            return (Factor * BigInteger.Pow(5, Negative), -Negative);
        }

        private static bool FitsLongDouble(string Value, FFloatFormat Format)
        {
            if (!TryScale(Value, out _, out var Coefficient, out long Power))
                return false;
            if (Coefficient.IsZero)
                return !HasNonZeroMantissa(Value);
            var Limits = Format switch
            {
                FFloatFormat.Extended80 => Extended80Limits,
                FFloatFormat.Binary128 => Binary128Limits,
                _ => Binary64Limits,
            };
            // std::from_chars rounds to the nearest representable value. Values strictly
            // above half the smallest subnormal round to a nonzero value; values at or
            // above half an ulp above the largest finite value round to infinity.
            return CompareScaled(Coefficient, Power, Limits.UnderNumerator, Limits.UnderPower) > 0 &&
                   CompareScaled(Coefficient, Power, Limits.OverflowNumerator, Limits.OverflowPower) < 0;
        }

        private static bool TryScale(string Value, out int Sign, out BigInteger Coefficient, out long Power)
        {
            Sign = 1;
            Coefficient = BigInteger.Zero;
            Power = 0;
            if (Value.Length == 0 || Value.StartsWith('+') || Value != Value.Trim())
                return false;
            int Index = 0;
            if (Value[0] == '-')
            {
                Sign = -1;
                Index = 1;
            }
            int Dot = -1;
            var Digits = new StringBuilder();
            for (; Index < Value.Length; ++Index)
            {
                char Character = Value[Index];
                if (Character == '.')
                {
                    if (Dot >= 0)
                        return false;
                    Dot = Digits.Length;
                    continue;
                }
                if (Character is 'e' or 'E')
                    break;
                if (Character is < '0' or > '9')
                    return false;
                Digits.Append(Character);
            }
            if (Digits.Length == 0)
                return false;
            bool bZero = Digits.ToString().All(Character => Character == '0');
            long Exponent = 0;
            if (Index < Value.Length &&
                !long.TryParse(Value[(Index + 1)..], NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture, out Exponent))
                return false;
            if (Exponent > 100000 || Exponent < -100000)
            {
                if (!bZero)
                    return false;
                Exponent = 0;
            }
            if (bZero)
            {
                Coefficient = BigInteger.Zero;
                Power = 0;
                return true;
            }
            int Fraction = Dot < 0 ? 0 : Digits.Length - Dot;
            int TrailingZeros = 0;
            while (Digits.Length > 1 && Digits[^1] == '0')
            {
                Digits.Length--;
                ++TrailingZeros;
            }
            Coefficient = BigInteger.Parse(Digits.ToString(), CultureInfo.InvariantCulture);
            Power = Exponent - Fraction + TrailingZeros;
            return true;
        }

        private static int CompareScaled(BigInteger Left, long LeftPower, BigInteger Right, long RightPower)
        {
            if (Left.IsZero)
                return Right.IsZero ? 0 : -1;
            if (Right.IsZero)
                return 1;
            string LeftText = Left.ToString();
            string RightText = Right.ToString();
            long LeftMagnitude = LeftText.Length + LeftPower;
            long RightMagnitude = RightText.Length + RightPower;
            if (LeftMagnitude != RightMagnitude)
                return LeftMagnitude < RightMagnitude ? -1 : 1;
            if (LeftPower > RightPower)
                LeftText = LeftText.PadRight((int)(LeftText.Length + (LeftPower - RightPower)), '0');
            else if (RightPower > LeftPower)
                RightText = RightText.PadRight((int)(RightText.Length + (RightPower - LeftPower)), '0');
            return string.CompareOrdinal(LeftText, RightText);
        }

        private static bool ValidDefault(FParameter Parameter, string Value)
        {
            switch (Parameter.Kind)
            {
                case FValueKind.String:
                case FValueKind.Object:
                    return true;
                case FValueKind.Boolean:
                    return Value is "true" or "false";
                case FValueKind.Number:
                    if (Value.StartsWith('+') || Value != Value.Trim())
                        return false;
                    if (StripValueQualifications(Parameter.NativeType) == "float")
                        return float.TryParse(Value, NumberStyles.Float, CultureInfo.InvariantCulture, out float Single) &&
                               float.IsFinite(Single) && (Single != 0 || !HasNonZeroMantissa(Value));
                    if (StripValueQualifications(Parameter.NativeType) == "long double" &&
                        Parameter.FloatFormat != FFloatFormat.Binary64)
                        return FitsLongDouble(Value, Parameter.FloatFormat);
                    // 未知 long double 布局继续按 double 的安全子集拒绝，避免生成运行期无法解析的值。
                    return double.TryParse(Value, NumberStyles.Float, CultureInfo.InvariantCulture, out double Number) &&
                           double.IsFinite(Number) && (Number != 0 || !HasNonZeroMantissa(Value));
                case FValueKind.Enum:
                    return Parameter.EnumValues.Contains(Value, StringComparer.Ordinal);
                case FValueKind.Integer:
                    bool bUnsigned = Parameter.NativeKind is CXTypeKind.CXType_UChar or CXTypeKind.CXType_UShort or
                        CXTypeKind.CXType_UInt or CXTypeKind.CXType_ULong or CXTypeKind.CXType_ULongLong or
                        CXTypeKind.CXType_Char_U || (Parameter.NativeKind == CXTypeKind.CXType_WChar && Parameter.TypeSize == 2);
                    if (Value.StartsWith('+') || (bUnsigned && Value.StartsWith('-')) ||
                        !BigInteger.TryParse(Value, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture, out var Integer))
                        return false;
                    int Bits = Parameter.TypeSize * 8;
                    if (Bits <= 0)
                        return false;
                    BigInteger Maximum = bUnsigned ? (BigInteger.One << Bits) - 1 : (BigInteger.One << (Bits - 1)) - 1;
                    BigInteger Minimum = bUnsigned ? BigInteger.Zero : -(BigInteger.One << (Bits - 1));
                    return Integer >= Minimum && Integer <= Maximum;
            }
            return false;
        }

        /// <summary>按值传递或 const 左值引用可以安全转换为 CLI 文本，其他引用形式不支持。</summary>
        private static unsafe bool TryUnwrapValueType(CXType Native, out CXType ValueType)
        {
            var CanonicalType = clang.getCanonicalType(Native);
            if (CanonicalType.kind == CXTypeKind.CXType_LValueReference)
            {
                var Pointee = clang.getCanonicalType(clang.getPointeeType(CanonicalType));
                if (clang.isConstQualifiedType(Pointee) == 0)
                {
                    ValueType = default;
                    return false;
                }
                CanonicalType = Pointee;
            }
            else if (CanonicalType.kind == CXTypeKind.CXType_RValueReference)
            {
                ValueType = default;
                return false;
            }
            ValueType = clang.getCanonicalType(CanonicalType);
            return true;
        }

        /// <summary>将 CLI 支持的标量和枚举映射到稳定的机器类型，并保留枚举名称。</summary>
        private static unsafe bool ClassifyValue(CXType Native, string Origin, out FValueKind Kind, out string[] EnumValues)
        {
            EnumValues = [];
            Kind = FValueKind.Object;
            if (!TryUnwrapValueType(Native, out var CanonicalType))
                return false;
            string Name = StripValueQualifications(Canonical(CanonicalType));
            Kind = Name == "std::string" ? FValueKind.String : CanonicalType.kind switch
            {
                CXTypeKind.CXType_Bool => FValueKind.Boolean,
                CXTypeKind.CXType_Char_S or CXTypeKind.CXType_Char_U or CXTypeKind.CXType_SChar or
                    CXTypeKind.CXType_UChar or CXTypeKind.CXType_Short or CXTypeKind.CXType_UShort or
                    CXTypeKind.CXType_Int or CXTypeKind.CXType_UInt or CXTypeKind.CXType_Long or
                    CXTypeKind.CXType_ULong or CXTypeKind.CXType_LongLong or CXTypeKind.CXType_ULongLong or
                    CXTypeKind.CXType_WChar => FValueKind.Integer,
                CXTypeKind.CXType_Float or CXTypeKind.CXType_Double or CXTypeKind.CXType_LongDouble => FValueKind.Number,
                CXTypeKind.CXType_Enum => FValueKind.Enum,
                _ => FValueKind.Object
            };
            if (Kind != FValueKind.Enum)
                return Kind != FValueKind.Object;

            var Declaration = clang.getTypeDeclaration(CanonicalType);
            var Values = new List<string>();
            Declaration.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind == CXCursor_EnumConstantDecl)
                    Values.Add(GetSpelling(Child.Spelling));
                return CXChildVisit_Continue;
            }, default);
            if (Values.Count == 0)
            {
                Console.Error.WriteLine($"AgentHeaderTool: {Origin}: enum {Name} has no visible values");
                return false;
            }
            EnumValues = Values.ToArray();
            return true;
        }

        private static string? GetQualifiedName(CXCursor Function, string Origin)
        {
            var Name = GetSpelling(Function.Spelling);
            var Parent = clang.getCursorSemanticParent(Function);
            while (Parent.Kind is CXCursor_Namespace or CXCursor_ClassDecl or CXCursor_StructDecl)
            {
                string Scope = GetSpelling(Parent.Spelling);
                if (Scope.Length == 0)
                {
                    return Error<string>($"{Origin}: anonymous namespace");
                }

                Name = Scope + "::" + Name;
                Parent = clang.getCursorSemanticParent(Parent);
            }
            if (Parent.Kind != CXCursor_TranslationUnit || Function.Linkage != CXLinkageKind.CXLinkage_External)
            {
                return Error<string>($"{Origin}: expected a declaration with external linkage");
            }

            return Name;
        }

        /// <summary>在同一个翻译单元中关联活动分支的宏和 AST，依赖头只用于解析。</summary>
        public static unsafe List<FCommand>? Scan(
            string Header, string[] Flags, CXUnsavedFile[] Overlay,
            HashSet<string> Dependencies, List<FReflectedType> Types, string? Body,
            out List<FSTSType> TypeScriptTypes, out List<FSTSFunction> TypeScriptFunctions,
            out List<FSTSStaticValue> TypeScriptStaticValues)
        {
            TypeScriptTypes = [];
            TypeScriptFunctions = [];
            TypeScriptStaticValues = [];
            using var ClangIndex = CXIndex.Create(false, false);
            using var Unit = CXTranslationUnit.Parse(ClangIndex, Header, Flags, Overlay,
                CXTranslationUnit_DetailedPreprocessingRecord | CXTranslationUnit_SkipFunctionBodies);
            for (uint Index = 0; Index < Unit.NumDiagnostics; ++Index)
            {
                using var Diagnostic = Unit.GetDiagnostic(Index);
                if (Diagnostic.Severity >= CXDiagnosticSeverity.CXDiagnostic_Error)
                {
                    return Error<List<FCommand>>($"{Diagnostic.Location}: {Diagnostic}");
                }
            }

            string Triple = TargetTriple(Flags, Unit);
            var Expansions = new Dictionary<uint, uint>();
            var Markers = new List<CXCursor>();
            var Includes = new List<string>();
            var Declarations = new Dictionary<uint, CXCursor>();
            var Variables = new Dictionary<uint, CXCursor>();
            var FunctionTargets = new Dictionary<uint, CXCursor>();
            var ParsedOptions = new Dictionary<uint, FAnnotationOptions>();
            Unit.Cursor.VisitChildren((Cursor, Parent, ClientData) =>
            {
                if (Cursor.Kind == CXCursor_InclusionDirective)
                {
                    var IncludedFile = Cursor.IncludedFile;
                    if (IncludedFile.Handle != 0)
                    {
                        var FilePath = GetSpelling(clang.File_tryGetRealPathName(IncludedFile));
                        if (FilePath.Length > 0)
                        {
                            Dependencies.Add(FilePath);
                        }
                    }
                }
                if (!Cursor.Location.IsFromMainFile)
                {
                    return CXChildVisit_Continue;
                }

                if (Cursor.Kind == CXCursor_InclusionDirective)
                {
                    Includes.Add(GetSpelling(Cursor.Spelling));
                }

                if (Cursor.Kind == CXCursor_MacroExpansion)
                {
                    Expansions[GetOffset(Cursor.Extent.Start)] = GetOffset(Cursor.Extent.End);
                }
                if (Cursor.Kind == CXCursor_MacroExpansion && GetSpelling(Cursor.Spelling) is
                    "AGENT_CONSTRUCTOR" or "AGENT_FUNCTION" or "AGENT_CLASS" or "AGENT_STRUCT" or "AGENT_ENUM" or
                    "AGENT_PROPERTY" or "AGENT_GENERATED_BODY")
                {
                    Markers.Add(Cursor);
                }

                if (Cursor.Kind is CXCursor_FunctionDecl or CXCursor_ClassDecl or CXCursor_EnumDecl or CXCursor_StructDecl)
                {
                    Declarations[GetOffset(Cursor.Extent.Start)] = Cursor;
                }
                if (Cursor.Kind == CXCursor_VarDecl)
                {
                    Variables[GetOffset(Cursor.Extent.Start)] = Cursor;
                }

                return Cursor.Kind is CXCursor_Namespace or CXCursor_StructDecl or CXCursor_ClassDecl ? CXChildVisit_Recurse : CXChildVisit_Continue;
            }, default);

            if (Body != null && (Includes.Count == 0 ||
                !Body.Replace('\\', '/').EndsWith("/" + Includes[^1], StringComparison.Ordinal)))
            {
                return Error<List<FCommand>>($"{Header}: expected {Body} as the last include");
            }

            var Source = File.ReadAllBytes(Header);
            var Commands = new List<FCommand>();
            foreach (var Marker in Markers)
            {
                Marker.Location.GetFileLocation(out _, out uint Line, out _, out uint Start);
                uint End = GetOffset(Marker.Extent.End);
                string Origin = $"{Header}:{Line}";
                string Annotation = GetSpelling(Marker.Spelling);
                string Macro = Encoding.UTF8.GetString(Source.AsSpan((int)Start, (int)(End - Start)));
                string Content = Macro[(Macro.IndexOf('(') + 1)..^1].Trim();
                var Options = ParseAnnotationOptions(Annotation, Content, Origin);
                if (Options == null)
                {
                    return null;
                }
                ParsedOptions[Start] = Options;
                if (Annotation is "AGENT_ENUM" or "AGENT_CLASS" or "AGENT_STRUCT")
                {
                    if (!Declarations.TryGetValue(GetDeclarationOffset(Marker, Source, Expansions, Declarations.Keys), out var NativeType))
                    {
                        return Error<List<FCommand>>($"{Origin}: missing type after {Annotation}");
                    }

                    var Info = ReadType(NativeType, Annotation, Markers, Source, Origin, Body != null, Expansions);
                    if (Info == null)
                    {
                        return null;
                    }

                    Types.Add(Info);
                    continue;
                }
                if (Annotation != "AGENT_FUNCTION")
                {
                    continue;
                }

                if (!Options.CLIImport && !Options.TSExport)
                {
                    continue;
                }
                var Values = new Dictionary<string, string>();
                var Defaults = new Dictionary<string, string>(StringComparer.Ordinal);
                foreach (string Option in Options.CliOptions.Where(Value => Value != "CLIImport"))
                {
                    var DefaultMatch = Regex.Match(Option, @"^CLIDefault\((.*)\)$");
                    if (DefaultMatch.Success)
                    {
                        var Assignments = SplitOptions(DefaultMatch.Groups[1].Value);
                        if (Assignments == null || Assignments.Length == 0)
                            return Error<List<FCommand>>($"{Origin}: invalid CLI option {Option}");
                        foreach (string Assignment in Assignments)
                        {
                            var AssignmentMatch = Regex.Match(Assignment, """^([A-Za-z_]\w*)\s*=\s*("(?:[^"\\]|\\.)*")$""");
                            if (!AssignmentMatch.Success)
                                return Error<List<FCommand>>($"{Origin}: invalid CLI default {Assignment}");
                            string? Default = JsonSerializer.Deserialize<string>(AssignmentMatch.Groups[2].Value);
                            if (Default == null || !Defaults.TryAdd(AssignmentMatch.Groups[1].Value, Default))
                                return Error<List<FCommand>>($"{Origin}: duplicate or invalid CLI default {Assignment}");
                        }
                        continue;
                    }
                    var Match = Regex.Match(Option, """^(CLICategory|CLIName|CLIReceiver)\s*=\s*"([a-z][a-z0-9-]*)"$""");
                    if (!Match.Success || !Values.TryAdd(Match.Groups[1].Value, Match.Groups[2].Value))
                        return Error<List<FCommand>>($"{Origin}: invalid CLI option {Option}");
                }
                string Category = "", Name = "";
                Values.TryGetValue("CLICategory", out string? CategoryValue);
                Values.TryGetValue("CLIName", out string? NameValue);
                Category = CategoryValue ?? "";
                Name = NameValue ?? "";
                if (Options.CLIImport && (CategoryValue == null || Category == "commands" || NameValue == null))
                {
                    return Error<List<FCommand>>($"{Origin}: expected CLIName and non-reserved CLICategory");
                }
                if (!Options.CLIImport)
                {
                    Values.Clear();
                }

                Values.TryGetValue("CLIReceiver", out string? Receiver);
                CXCursor? EnclosingType = Declarations.Values
                    .Where(Cursor => Cursor.Kind is CXCursor_ClassDecl or CXCursor_StructDecl &&
                        GetOffset(Cursor.Extent.Start) < Start && Start < GetOffset(Cursor.Extent.End))
                    .OrderBy(Cursor => GetOffset(Cursor.Extent.End) - GetOffset(Cursor.Extent.Start))
                    .Select(Cursor => (CXCursor?)Cursor)
                    .FirstOrDefault();
                CXCursor Function;
                if (EnclosingType is { } Type)
                {
                    var Members = new List<CXCursor>();
                    Type.VisitChildren((Child, _, _) =>
                    {
                        Members.Add(Child);
                        return CXChildVisit_Continue;
                    }, default);
                    uint MemberStart = GetDeclarationOffset(Marker, Source, Expansions, Members.Select(Member => GetOffset(Member.Extent.Start)));
                    Function = Members.FirstOrDefault(Member => GetOffset(Member.Extent.Start) == MemberStart);
                    if (Function.Kind != CXCursor_CXXMethod || clang.Cursor_isVariadic(Function) != 0)
                        return Error<List<FCommand>>($"{Origin}: expected a non-variadic member method after AGENT_FUNCTION");
                    if (clang.Type_getCXXRefQualifier(clang.getCursorType(Function)) == CXRefQualifierKind.CXRefQualifier_RValue)
                        return Error<List<FCommand>>($"{Origin}: rvalue-qualified CLI method requires ownership transfer");
                    if (GetSpelling(clang.getCursorType(Function).Spelling).Contains("volatile", StringComparison.Ordinal))
                        return Error<List<FCommand>>($"{Origin}: volatile-qualified CLI method is not supported");
                }
                else
                {
                    if (Receiver != null)
                        return Error<List<FCommand>>($"{Origin}: CLIReceiver is only valid for member methods");
                    End = GetDeclarationOffset(Marker, Source, Expansions, Declarations.Keys);
                    if (!Declarations.TryGetValue(End, out Function) || Function.Kind != CXCursor_FunctionDecl || clang.Cursor_isVariadic(Function) != 0)
                        return Error<List<FCommand>>($"{Origin}: expected a non-variadic free function or member method after AGENT_FUNCTION");
                }

                FunctionTargets[Start] = Function;
                if (!Options.CLIImport)
                {
                    continue;
                }

                var Qualified = GetQualifiedName(Function, Origin);
                if (Qualified == null)
                    return null;
                string? OwnerType = EnclosingType == null ? null : Qualified[..^(GetSpelling(Function.Spelling).Length + 2)];
                bool bInstance = EnclosingType != null && clang.CXXMethod_isStatic(Function) == 0;
                if (EnclosingType != null && !Types.Any(Type => Type.Name == OwnerType))
                    return Error<List<FCommand>>($"{Origin}: CLI member method requires AGENT_CLASS or AGENT_STRUCT on {OwnerType}");
                if (EnclosingType != null && !bInstance && Receiver != null)
                    return Error<List<FCommand>>($"{Origin}: CLIReceiver is only valid for instance methods");
                string? HelperName = EnclosingType == null ? null : $"CallCLI{Commands.Count}";
                string? PointerType = EnclosingType == null ? null : GetMethodPointerType(Function, OwnerType!);

                var Parameters = new List<string>();
                var Objects = new List<string?>();
                var NativeParameters = new List<string>();
                var ParameterInfo = new List<FParameter>();
                for (uint Index = 0; Index < clang.Cursor_getNumArguments(Function); ++Index)
                {
                    var Argument = clang.Cursor_getArgument(Function, Index);
                    string Parameter = GetSpelling(Argument.Spelling);
                    string NativeType = Canonical(clang.getCursorType(Argument));
                    // 指针参数只支持记录类型，实际对象由宿主的 ObjectResolver 特化提供。
                    var ArgumentType = clang.getCursorType(Argument);
                    string? ObjectType = null;
                    if (ArgumentType.kind == CXTypeKind.CXType_Pointer)
                    {
                        var Pointee = clang.getCanonicalType(clang.getPointeeType(ArgumentType));
                        if (Pointee.kind == CXTypeKind.CXType_Record)
                        {
                            ObjectType = GetSpelling(Pointee.Spelling);
                        }
                    }
                    Objects.Add(ObjectType);
                    FValueKind Kind = FValueKind.Object;
                    string[] EnumValues = [];
                    if (ObjectType == null && !ClassifyValue(ArgumentType, Origin, out Kind, out EnumValues))
                        return Error<List<FCommand>>($"{Origin}: unsupported parameter '{NativeType} {Parameter}', expected a string, scalar, enum or object pointer");
                    if (Parameter.Length == 0)
                        return Error<List<FCommand>>($"{Origin}: unnamed parameter is not supported");
                    Kind = ObjectType != null ? FValueKind.Object : Kind;

                    Parameters.Add(Parameter);
                    NativeParameters.Add(ObjectType == null ? NativeType : ObjectType + "*");
                    var CanonicalParameter = clang.getCanonicalType(ArgumentType);
                    if (CanonicalParameter.kind == CXTypeKind.CXType_LValueReference)
                        CanonicalParameter = clang.getCanonicalType(clang.getPointeeType(CanonicalParameter));
                    int TypeSize = (int)clang.Type_getSizeOf(CanonicalParameter);
                    ParameterInfo.Add(new(Parameter, NativeType, ObjectType, Kind, EnumValues, null,
                        CanonicalParameter.kind, TypeSize, LongDoubleFormat(NativeType, TypeSize, Triple, Flags)));
                }
                if (bInstance)
                {
                    string ReceiverName = Receiver ?? OwnerType!.Split("::").Last();
                    Parameters.Insert(0, ReceiverName);
                    Objects.Insert(0, OwnerType);
                    NativeParameters.Insert(0, OwnerType + "*");
                    ParameterInfo.Insert(0, new(ReceiverName, OwnerType + "*", OwnerType, FValueKind.Object, []));
                }
                foreach (var (ParameterName, Default) in Defaults)
                {
                    int Index = ParameterInfo.FindIndex(Parameter => Parameter.Name == ParameterName);
                    if (Index < 0)
                        return Error<List<FCommand>>($"{Origin}: CLI default refers to unknown parameter '{ParameterName}'");
                    if (!ValidDefault(ParameterInfo[Index], Default))
                        return Error<List<FCommand>>($"{Origin}: invalid CLI default for parameter '{ParameterName}'");
                    ParameterInfo[Index] = ParameterInfo[Index] with { DefaultValue = Default };
                }
                string Result = Canonical(clang.getCursorResultType(Function));
                bool bReturnsVoid = Result == "void";
                string ResultValue = Result;
                var Expected = Regex.Match(Result, @"^std::expected<(.*), std::string>$");
                if (Expected.Success)
                {
                    ResultValue = Expected.Groups[1].Value;
                    bReturnsVoid = ResultValue == "void";
                }
                FValueKind ResultKind = FValueKind.String;
                string[] ResultEnumValues = [];
                CXType ResultCursorType = clang.getCursorResultType(Function);
                if (Expected.Success && !bReturnsVoid)
                    ResultCursorType = clang.Type_getTemplateArgumentAsType(ResultCursorType, 0);
                if (!bReturnsVoid && !ClassifyValue(ResultCursorType, Origin, out ResultKind, out ResultEnumValues))
                {
                    ResultKind = ResultValue switch
                    {
                        "std::string" => FValueKind.String,
                        "bool" => FValueKind.Boolean,
                        "float" or "double" or "long double" => FValueKind.Number,
                        "char" or "signed char" or "unsigned char" or "short" or "unsigned short" or
                            "int" or "unsigned" or "long" or "unsigned long" or "long long" or
                            "unsigned long long" or "wchar_t" => FValueKind.Integer,
                        _ => FValueKind.Object
                    };
                    if (ResultKind == FValueKind.Object)
                    {
                        CXCursor? EnumDeclaration = Declarations.Values.FirstOrDefault(Cursor => Cursor.Kind == CXCursor_EnumDecl &&
                            GetQualifiedName(Cursor, Origin) == ResultValue);
                        if (EnumDeclaration is { } Declaration)
                            ClassifyValue(clang.getCursorType(Declaration), Origin, out ResultKind, out ResultEnumValues);
                    }
                    if (ResultKind == FValueKind.Object)
                        return Error<List<FCommand>>($"{Origin}: unsupported return value type {ResultValue}");
                }

                Commands.Add(new(Category, Name, Qualified,
                    GetDocumentation(Encoding.UTF8.GetString(Source, 0, (int)Start)), Parameters.ToArray(),
                    Origin, bReturnsVoid, Objects.ToArray(), NativeParameters.ToArray(), Result,
                    ParameterInfo.ToArray(), new FResult(ResultValue, ResultKind, ResultEnumValues, bReturnsVoid),
                    HelperName, OwnerType, bInstance, PointerType));
            }
            var TypeScript = ScanTypeScript(Markers, Declarations, Variables, FunctionTargets,
                ParsedOptions, Source, Expansions, Types, Unit);
            if (TypeScript == null)
            {
                return null;
            }
            TypeScriptTypes.AddRange(TypeScript.Types);
            TypeScriptFunctions.AddRange(TypeScript.Functions);
            TypeScriptStaticValues.AddRange(TypeScript.StaticValues);
            return Commands;
        }
    }
}
