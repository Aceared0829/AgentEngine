using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using ClangSharp.Interop;
using static ClangSharp.Interop.CXCursorKind;
using static ClangSharp.Interop.CXChildVisitResult;

namespace AgentEngine.ReflectionCodeGen
{
    internal static partial class Scanner
    {
        private static bool Diagnostic(string Message)
        {
            Console.Error.WriteLine($"AgentHeaderTool: {Message}");
            return false;
        }

        private static readonly Regex TSIdentifier = new(@"^[A-Za-z_$][A-Za-z0-9_$]*$", RegexOptions.Compiled);
        private static readonly HashSet<string> TSReserved = new(StringComparer.Ordinal)
        {
            "break", "case", "catch", "class", "const", "continue", "debugger", "default", "delete", "do", "else",
            "enum", "export", "extends", "false", "finally", "for", "function", "if", "import", "in", "instanceof",
            "new", "null", "return", "super", "switch", "this", "throw", "true", "try", "typeof", "var", "void",
            "while", "with", "implements", "interface", "let", "package", "private", "protected", "public", "static", "yield",
            "await", "eval", "arguments"
        };

        private static bool IsTSIdentifier(string? Name) => Name != null && TSIdentifier.IsMatch(Name) && !TSReserved.Contains(Name);

        private static FAnnotationOptions? ParseAnnotationOptions(string Annotation, string Content, string Origin)
        {
            string[] Options = Content.Length == 0 ? [] : SplitOptions(Content) ?? [];
            if (Content.Length > 0 && Options.Length == 0)
                return Error<FAnnotationOptions>($"{Origin}: malformed {Annotation} options '{Content}'");

            bool bExport = false, bReadOnly = false, bReadWrite = false, bLegacyReadOnly = false;
            bool bSubclassable = false, bOverride = false, bCLI = false;
            string? TSName = null;
            var CliOptions = new List<string>();
            var Seen = new HashSet<string>(StringComparer.Ordinal);
            foreach (string Raw in Options)
            {
                string Option = Raw.Trim();
                if (Option.Length == 0)
                    return Error<FAnnotationOptions>($"{Origin}: empty {Annotation} option");
                if (!Seen.Add(Option))
                    return Error<FAnnotationOptions>($"{Origin}: duplicate {Annotation} option '{Option}'");

                if (Option == "TSExport")
                {
                    if (Annotation is not ("AGENT_ENUM" or "AGENT_STRUCT" or "AGENT_CLASS" or
                        "AGENT_PROPERTY" or "AGENT_FUNCTION" or "AGENT_CONSTRUCTOR"))
                        return Error<FAnnotationOptions>($"{Origin}: TSExport is not valid on {Annotation}");
                    bExport = true;
                }
                else if (Option is "TSReadOnly" or "TSReadWrite")
                {
                    if (Annotation != "AGENT_PROPERTY")
                        return Error<FAnnotationOptions>($"{Origin}: {Option} is only valid on AGENT_PROPERTY");
                    bReadOnly |= Option == "TSReadOnly";
                    bReadWrite |= Option == "TSReadWrite";
                }
                else if (Option == "ReadOnly")
                {
                    if (Annotation != "AGENT_PROPERTY")
                        return Error<FAnnotationOptions>($"{Origin}: legacy ReadOnly is only valid on AGENT_PROPERTY");
                    bLegacyReadOnly = true;
                }
                else if (Option == "TSSubclassable")
                {
                    if (Annotation != "AGENT_CLASS")
                        return Error<FAnnotationOptions>($"{Origin}: TSSubclassable is only valid on AGENT_CLASS");
                    bSubclassable = true;
                }
                else if (Option == "TSOverride")
                {
                    if (Annotation != "AGENT_FUNCTION")
                        return Error<FAnnotationOptions>($"{Origin}: TSOverride is only valid on AGENT_FUNCTION");
                    bOverride = true;
                }
                else if (Option.StartsWith("TSName", StringComparison.Ordinal))
                {
                    if (Annotation is not ("AGENT_ENUM" or "AGENT_STRUCT" or "AGENT_CLASS" or
                        "AGENT_PROPERTY" or "AGENT_FUNCTION"))
                        return Error<FAnnotationOptions>($"{Origin}: TSName is not valid on {Annotation}");
                    if (TSName != null)
                        return Error<FAnnotationOptions>($"{Origin}: duplicate TSName option");
                    var Match = Regex.Match(Option, """^TSName\s*=\s*("(?:[^"\\]|\\.)*")$""");
                    if (!Match.Success)
                        return Error<FAnnotationOptions>($"{Origin}: invalid TSName option '{Option}'");
                    TSName = JsonSerializer.Deserialize<string>(Match.Groups[1].Value);
                    if (!IsTSIdentifier(TSName))
                        return Error<FAnnotationOptions>($"{Origin}: invalid TypeScript identifier '{TSName}'");
                }
                else if (Option == "CLIImport")
                {
                    if (Annotation != "AGENT_FUNCTION")
                        return Error<FAnnotationOptions>($"{Origin}: CLIImport is only valid on AGENT_FUNCTION");
                    bCLI = true;
                }
                else if (Regex.IsMatch(Option, @"^CLI(?:Category|Name|Receiver)\s*=") ||
                    Option.StartsWith("CLIDefault(", StringComparison.Ordinal))
                {
                    if (Annotation != "AGENT_FUNCTION")
                        return Error<FAnnotationOptions>($"{Origin}: {Option} is only valid on AGENT_FUNCTION");
                    CliOptions.Add(Option);
                }
                else
                {
                    return Error<FAnnotationOptions>($"{Origin}: invalid {Annotation} option '{Option}'");
                }
            }

            if ((bReadOnly && bReadWrite) || (bLegacyReadOnly && (bReadOnly || bReadWrite)))
                return Error<FAnnotationOptions>($"{Origin}: TSReadOnly and TSReadWrite are mutually exclusive");
            if ((bReadOnly || bReadWrite || bSubclassable || bOverride || TSName != null) && !bExport)
                return Error<FAnnotationOptions>($"{Origin}: TypeScript options require TSExport");
            if (Annotation == "AGENT_PROPERTY" && bExport && !bReadOnly && !bReadWrite)
                return Error<FAnnotationOptions>($"{Origin}: TS property requires TSReadOnly or TSReadWrite");
            if (CliOptions.Count > 0 && !bCLI)
                return Error<FAnnotationOptions>($"{Origin}: CLI options require CLIImport");
            return new(bExport, bReadOnly, bReadWrite, bLegacyReadOnly, bSubclassable, bOverride,
                TSName, bCLI, CliOptions.ToArray());
        }

        private static string NamespacePath(CXCursor Cursor)
        {
            var Parts = new List<string>();
            var Parent = clang.getCursorSemanticParent(Cursor);
            while (Parent.Kind == CXCursor_Namespace)
            {
                string Name = GetSpelling(Parent.Spelling);
                if (Name.Length > 0)
                    Parts.Add(Name);
                Parent = clang.getCursorSemanticParent(Parent);
            }
            Parts.Reverse();
            return string.Join(".", Parts);
        }

        private static string NativeNamespacePath(string NativeName) =>
            string.Join(".", NativeName.Split("::")[..^1]);

        private static string CombinePath(string Prefix, string Name) =>
            Prefix.Length == 0 ? Name : Prefix + "." + Name;

        private static string ArrayTSType(string Element) =>
            (Element.Contains(" | ", StringComparison.Ordinal) ? "(" + Element + ")" : Element) + "[]";

        // std::array 的第二个模板实参是整数常量；在规范化拼写中按顶层逗号切出。
        private static int ArraySize(string ValueType)
        {
            int Open = ValueType.IndexOf('<');
            if (Open < 0)
                return -1;
            int Depth = 0, LastComma = -1;
            for (int Index = Open; Index < ValueType.Length; ++Index)
            {
                char Character = ValueType[Index];
                if (Character == '<')
                    ++Depth;
                else if (Character == '>')
                {
                    if (--Depth == 0)
                        break;
                }
                else if (Character == ',' && Depth == 1)
                    LastComma = Index;
            }
            if (LastComma < 0)
                return -1;
            int Close = ValueType.LastIndexOf('>');
            if (Close <= LastComma)
                return -1;
            string Text = ValueType[(LastComma + 1)..Close].Trim();
            int Digits = Text.Length;
            while (Digits > 0 && !char.IsDigit(Text[Digits - 1]))
                --Digits;
            return int.TryParse(Text[..Digits], out int Size) && Size >= 0 ? Size : -1;
        }

        private static bool HasTopLevelComma(string ValueType)
        {
            int Open = ValueType.IndexOf('<');
            if (Open < 0)
                return false;
            int Depth = 0;
            for (int Index = Open; Index < ValueType.Length; ++Index)
            {
                char Character = ValueType[Index];
                if (Character == '<')
                    ++Depth;
                else if (Character == '>')
                {
                    if (--Depth == 0)
                        break;
                }
                else if (Character == ',' && Depth == 1)
                    return true;
            }
            return false;
        }

        private static unsafe FSType? ClassifyTSType(CXType Native, bool bParameter, string Origin,
            List<FSTSType> Types, bool bAllowUniquePtr = false)
        {
            var CanonicalType = clang.getCanonicalType(Native);
            if (Canonical(CanonicalType).Contains("volatile", StringComparison.Ordinal))
                return Error<FSType>($"{Origin}: volatile-qualified types are not supported in TypeScript");
            if (CanonicalType.kind == CXTypeKind.CXType_RValueReference)
                return Error<FSType>($"{Origin}: rvalue references are not supported in TypeScript");

            bool bReference = CanonicalType.kind == CXTypeKind.CXType_LValueReference;
            bool bPointer = CanonicalType.kind == CXTypeKind.CXType_Pointer;
            var ValueCursor = CanonicalType;
            if (bReference || bPointer)
                ValueCursor = clang.getCanonicalType(clang.getPointeeType(CanonicalType));
            bool bReadOnly = clang.isConstQualifiedType(ValueCursor) != 0;
            string ValueType = StripValueQualifications(Canonical(ValueCursor));
            string NativeType = Canonical(CanonicalType);

            if (ValueType.StartsWith("std::unique_ptr<", StringComparison.Ordinal))
            {
                if (!bAllowUniquePtr)
                {
                    return bParameter
                        ? Error<FSType>($"{Origin}: std::unique_ptr parameters are not supported in TypeScript stage 2")
                        : Error<FSType>($"{Origin}: std::unique_ptr is not supported here in TypeScript stage 2; only a free function or static member return type can transfer ownership");
                }
                if (bReference || bPointer)
                    return Error<FSType>($"{Origin}: std::unique_ptr return value must be by value");
                if (bReadOnly)
                    return Error<FSType>($"{Origin}: const std::unique_ptr return value is not supported in TypeScript stage 2");
                if (HasTopLevelComma(ValueType))
                    return Error<FSType>($"{Origin}: std::unique_ptr with a custom deleter is not supported in TypeScript stage 2");
                var Pointee = clang.getCanonicalType(clang.Type_getTemplateArgumentAsType(ValueCursor, 0));
                if (Pointee.kind != CXTypeKind.CXType_Record ||
                    clang.getTypeDeclaration(Pointee).Kind != CXCursor_ClassDecl)
                    return Error<FSType>($"{Origin}: std::unique_ptr requires a class pointee in TypeScript stage 2");
                if (clang.isConstQualifiedType(Pointee) != 0)
                    return Error<FSType>($"{Origin}: std::unique_ptr<const T> is not supported in TypeScript stage 2");
                string PointeeName = GetQualifiedName(clang.getTypeDeclaration(Pointee), Origin) ?? "";
                if (PointeeName.Length == 0)
                    return null;
                var Export = Types.FirstOrDefault(Type => Type.NativeName == PointeeName && Type.Kind == "Class");
                string PointeeTS = Export?.Name ?? PointeeName.Split("::")[^1];
                return new FSType(FTSTypeKind.Class, NativeType, ValueType, PointeeTS, false, true, false, 0,
                    PointeeName) { UniquePtr = true };
            }

            var ContainerMatch = Regex.Match(ValueType, @"^std::(vector|deque|list|array|map|unordered_map|set|unordered_set)<");
            if (ValueType.StartsWith("std::optional<", StringComparison.Ordinal) || ContainerMatch.Success)
            {
                if (bPointer)
                    return Error<FSType>($"{Origin}: pointer to non-class type '{NativeType}' is not supported in TypeScript stage 2");
                if (bParameter && bReference && !bReadOnly)
                    return Error<FSType>($"{Origin}: writable container/optional reference '{NativeType}' is not supported in TypeScript stage 2; pass by value or const reference");
                string ContainerKind = ContainerMatch.Success ? ContainerMatch.Groups[1].Value : "";
                if (ContainerKind.Length == 0)
                {
                    var Element = ClassifyTSType(clang.Type_getTemplateArgumentAsType(ValueCursor, 0), false, Origin, Types);
                    if (Element == null)
                        return null;
                    return new FSType(FTSTypeKind.Optional, NativeType, ValueType, Element.TSType + " | undefined",
                        bReference, false, bReadOnly, 0, Element: Element);
                }
                if (ContainerKind is "map" or "unordered_map")
                {
                    var Key = ClassifyTSType(clang.Type_getTemplateArgumentAsType(ValueCursor, 0), false, Origin, Types);
                    if (Key == null)
                        return null;
                    var Value = ClassifyTSType(clang.Type_getTemplateArgumentAsType(ValueCursor, 1), false, Origin, Types);
                    if (Value == null)
                        return null;
                    return new FSType(FTSTypeKind.Map, NativeType, ValueType,
                        $"Map<{Key.TSType}, {Value.TSType}>", bReference, false, bReadOnly, 0, Key: Key, Value: Value);
                }
                var ElementType = ClassifyTSType(clang.Type_getTemplateArgumentAsType(ValueCursor, 0), false, Origin, Types);
                if (ElementType == null)
                    return null;
                if (ContainerKind == "array")
                {
                    int Size = ArraySize(ValueType);
                    if (Size < 0)
                        return Error<FSType>($"{Origin}: cannot determine std::array size for '{NativeType}'");
                    return new FSType(FTSTypeKind.FixedArray, NativeType, ValueType, ArrayTSType(ElementType.TSType),
                        bReference, false, bReadOnly, 0, Element: ElementType, FixedSize: Size);
                }
                if (ContainerKind is "set" or "unordered_set")
                    return new FSType(FTSTypeKind.Set, NativeType, ValueType, $"Set<{ElementType.TSType}>",
                        bReference, false, bReadOnly, 0, Element: ElementType);
                return new FSType(FTSTypeKind.Sequence, NativeType, ValueType, ArrayTSType(ElementType.TSType),
                    bReference, false, bReadOnly, 0, Element: ElementType);
            }

            FTSTypeKind Kind;
            string TSType;
            string? NativeName = null;
            string[] EnumValues = [];
            int Bits = 0;
            if (ValueCursor.kind == CXTypeKind.CXType_Void)
            {
                if (bParameter || bReference || bPointer)
                    return Error<FSType>($"{Origin}: void is only supported as a return type");
                return new(FTSTypeKind.Void, "void", "void", "void", false, false, false, 0);
            }
            if (ValueType == "std::string")
            {
                Kind = FTSTypeKind.String;
                TSType = "string";
            }
            else if (ValueCursor.kind == CXTypeKind.CXType_Bool)
            {
                Kind = FTSTypeKind.Boolean;
                TSType = "boolean";
            }
            else if (ValueType == "char8_t" || ValueCursor.kind is CXTypeKind.CXType_Char_S or CXTypeKind.CXType_Char_U or
                CXTypeKind.CXType_SChar or CXTypeKind.CXType_UChar or CXTypeKind.CXType_Short or
                CXTypeKind.CXType_UShort or CXTypeKind.CXType_Int or CXTypeKind.CXType_UInt or
                CXTypeKind.CXType_Long or CXTypeKind.CXType_ULong or CXTypeKind.CXType_LongLong or
                CXTypeKind.CXType_ULongLong or CXTypeKind.CXType_WChar or CXTypeKind.CXType_Char16 or
                CXTypeKind.CXType_Char32)
            {
                Kind = FTSTypeKind.Integer;
                Bits = (int)clang.Type_getSizeOf(ValueCursor) * 8;
                TSType = Bits == 64 ? "bigint" : "number";
            }
            else if (ValueCursor.kind is CXTypeKind.CXType_Float or CXTypeKind.CXType_Double or CXTypeKind.CXType_LongDouble)
            {
                Kind = FTSTypeKind.Number;
                TSType = "number";
            }
            else if (ValueCursor.kind == CXTypeKind.CXType_Enum)
            {
                Kind = FTSTypeKind.Enum;
                var Declaration = clang.getTypeDeclaration(ValueCursor);
                NativeName = GetQualifiedName(Declaration, Origin);
                if (NativeName == null)
                    return null;
                var Values = new List<string>();
                Declaration.VisitChildren((Child, _, _) =>
                {
                    if (Child.Kind == CXCursor_EnumConstantDecl)
                        Values.Add(GetSpelling(Child.Spelling));
                    return CXChildVisit_Continue;
                }, default);
                if (Values.Count == 0)
                    return Error<FSType>($"{Origin}: enum {NativeName} has no visible values");
                EnumValues = Values.ToArray();
                var Export = Types.FirstOrDefault(Type => Type.NativeName == NativeName && Type.Kind == "Enum");
                TSType = Export?.Name ?? NativeName.Split("::")[^1];
            }
            else if (ValueCursor.kind == CXTypeKind.CXType_Record)
            {
                var Declaration = clang.getTypeDeclaration(ValueCursor);
                bool bClass = Declaration.Kind == CXCursor_ClassDecl;
                Kind = bClass ? FTSTypeKind.Class : FTSTypeKind.Struct;
                NativeName = GetQualifiedName(Declaration, Origin);
                if (NativeName == null)
                    return null;
                var Export = Types.FirstOrDefault(Type => Type.NativeName == NativeName && Type.Kind == (bClass ? "Class" : "Struct"));
                TSType = Export?.Name ?? NativeName.Split("::")[^1];
                if (bClass && !bPointer && !bReference)
                    return Error<FSType>($"{Origin}: class {NativeName} by value is not supported; use a pointer or reference");
                if (!bClass && bPointer)
                    return Error<FSType>($"{Origin}: struct {NativeName} pointers are not supported in TypeScript stage 2");
                if (bPointer)
                    TSType += " | null";
            }
            else
            {
                return Error<FSType>($"{Origin}: unsupported TypeScript type '{NativeType}'");
            }

            if (bPointer && Kind != FTSTypeKind.Class)
                return Error<FSType>($"{Origin}: pointer to non-class type '{NativeType}' is not supported in TypeScript stage 2");
            if (bParameter && bReference && !bReadOnly && Kind != FTSTypeKind.Class)
                return Error<FSType>($"{Origin}: writable non-class reference '{NativeType}' is not supported in TypeScript stage 2");
            return new(Kind, NativeType, ValueType, TSType, bReference, bPointer, bReadOnly, Bits, NativeName, EnumValues);
        }

        private static List<FSTSParameter>? ReadTSParameters(CXCursor Function, string Origin, List<FSTSType> Types)
        {
            var Parameters = new List<FSTSParameter>();
            for (uint Index = 0; Index < clang.Cursor_getNumArguments(Function); ++Index)
            {
                var Argument = clang.Cursor_getArgument(Function, Index);
                string Name = GetSpelling(Argument.Spelling);
                if (Name.Length == 0)
                    Name = "arg" + Index;
                if (!IsTSIdentifier(Name))
                    return Error<List<FSTSParameter>>($"{Origin}: invalid TypeScript parameter name '{Name}'");
                var Type = ClassifyTSType(clang.getCursorType(Argument), true, Origin, Types);
                if (Type == null)
                    return null;
                Parameters.Add(new(Name, Type, false));
            }
            return Parameters;
        }

        private static FSType? ReadTSReturn(CXCursor Function, string Origin, List<FSTSType> Types,
            bool bAllowUniquePtr = true)
        {
            var Result = clang.getCursorResultType(Function);
            string ResultName = Canonical(Result);
            var Expected = Regex.Match(ResultName, @"^std::expected<(.*), std::string>$");
            if (ResultName.StartsWith("std::expected<", StringComparison.Ordinal))
            {
                if (!Expected.Success)
                    return Error<FSType>($"{Origin}: only std::expected<T, std::string> is supported");
                Result = clang.Type_getTemplateArgumentAsType(Result, 0);
            }
            var Type = ClassifyTSType(Result, false, Origin, Types, bAllowUniquePtr);
            return Expected.Success && Type != null ? Type with { Expected = true } : Type;
        }

        private static unsafe bool HasDeletedDestructor(CXCursor Type)
        {
            bool bDeleted = false;
            Type.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind == CXCursor_Destructor && clang.CXXMethod_isDeleted(Child) != 0)
                    bDeleted = true;
                return CXChildVisit_Continue;
            }, default);
            return bDeleted;
        }

        private static unsafe bool HasPrivateDestructor(CXCursor Type)
        {
            bool bPrivate = false;
            Type.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind == CXCursor_Destructor &&
                    clang.getCXXAccessSpecifier(Child) == CX_CXXAccessSpecifier.CX_CXXPrivate)
                    bPrivate = true;
                return CXChildVisit_Continue;
            }, default);
            return bPrivate;
        }

        private static unsafe bool IsAggregateType(CXCursor Type)
        {
            bool bAggregate = true;
            Type.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind is CXCursor_Constructor or CXCursor_CXXBaseSpecifier)
                    bAggregate = false;
                else if (Child.Kind == CXCursor_CXXMethod && clang.CXXMethod_isVirtual(Child) != 0)
                    bAggregate = false;
                else if (Child.Kind == CXCursor_FieldDecl &&
                    clang.getCXXAccessSpecifier(Child) != CX_CXXAccessSpecifier.CX_CXXPublic)
                    bAggregate = false;
                return CXChildVisit_Continue;
            }, default);
            return bAggregate;
        }

        private static unsafe bool HasFinalAttribute(CXCursor Cursor)
        {
            bool bFinal = false;
            Cursor.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind == CXCursor_CXXFinalAttr)
                    bFinal = true;
                return CXChildVisit_Continue;
            }, default);
            return bFinal;
        }

        private static CXCursor_ExceptionSpecificationKind ExceptionSpecification(CXCursor Method) =>
            (CXCursor_ExceptionSpecificationKind)clang.getCursorExceptionSpecificationType(Method);

        // noexcept(false) 允许生成可能抛出的 override；其余计算式无法可靠求值时拒绝。
        private static string? ComputedNoexceptExpression(CXCursor Method, CXTranslationUnit Unit)
        {
            var Tokens = Unit.Tokenize(Method.Extent);
            try
            {
                for (int Index = 0; Index + 1 < Tokens.Length; ++Index)
                {
                    if (GetSpelling(Tokens[Index].GetSpelling(Unit)) != "noexcept")
                        continue;
                    if (GetSpelling(Tokens[Index + 1].GetSpelling(Unit)) != "(")
                        continue;
                    var Expression = new StringBuilder();
                    int Depth = 0;
                    for (int Inner = Index + 1; Inner < Tokens.Length; ++Inner)
                    {
                        string Text = GetSpelling(Tokens[Inner].GetSpelling(Unit));
                        if (Text == "(")
                        {
                            if (Depth++ > 0)
                                Expression.Append('(');
                        }
                        else if (Text == ")")
                        {
                            if (--Depth == 0)
                                break;
                            Expression.Append(')');
                        }
                        else
                            Expression.Append(Text);
                    }
                    return Expression.ToString();
                }
            }
            finally
            {
                Unit.DisposeTokens(Tokens);
            }
            return null;
        }

        // 顶层 cv 不参与函数类型/虚覆盖匹配；引用与指针指向对象的 const/volatile 保留。
        private static string NormalizeSignatureType(string Type)
        {
            Type = Regex.Replace(Type, @"\s+", " ").Trim();
            if (Type.EndsWith("&", StringComparison.Ordinal))
                return Type;
            int Star = Type.LastIndexOf('*');
            if (Star >= 0)
            {
                string Tail = Type[(Star + 1)..].Trim();
                if (Tail.Length == 0 || Regex.IsMatch(Tail, @"^(?:(?:const|volatile)\s*)+$"))
                    return Type[..(Star + 1)].TrimEnd();
            }
            Type = Regex.Replace(Type, @"^(?:(?:const|volatile)\s+)+", "");
            Type = Regex.Replace(Type, @"(?:\s+(?:const|volatile))+$", "");
            return Type.Trim();
        }

        // 用于跨继承层匹配同名同签名的虚覆盖：参数按规范化类型比较，返回类型不参与。
        private static unsafe string MethodKey(CXCursor Method)
        {
            var Parts = new List<string> { GetSpelling(Method.Spelling) };
            for (uint Index = 0; Index < clang.Cursor_getNumArguments(Method); ++Index)
            {
                var Argument = clang.Cursor_getArgument(Method, Index);
                Parts.Add(NormalizeSignatureType(Canonical(clang.getCursorType(Argument))));
            }
            Parts.Add(clang.CXXMethod_isConst(Method) != 0 ? "const" : "");
            var Ref = clang.Type_getCXXRefQualifier(clang.getCursorType(Method));
            Parts.Add(Ref == CXRefQualifierKind.CXRefQualifier_LValue ? "&" :
                Ref == CXRefQualifierKind.CXRefQualifier_RValue ? "&&" : "");
            return string.Join("|", Parts);
        }

        private static string MethodMetadataKey(FSTSMethod Method) =>
            string.Join("|", new[] { Method.NativeName }
                .Concat(Method.Parameters.Select(Parameter => NormalizeSignatureType(Parameter.Type.NativeType)))
                .Concat(new[] { Method.Const ? "const" : "", Method.LValueQualified ? "&" : "" }));

        // 收集类自身与继承链中仍未覆盖的纯虚方法，返回需要由 TSOverride 显式覆盖的签名。
        private static unsafe void CollectPureVirtuals(CXCursor Type, HashSet<string> Overrides,
            List<(string Key, string Name)> Pending)
        {
            var Declared = new List<CXCursor>();
            Type.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind == CXCursor_CXXMethod)
                    Declared.Add(Child);
                return CXChildVisit_Continue;
            }, default);
            foreach (var Method in Declared)
            {
                string Key = MethodKey(Method);
                if (clang.CXXMethod_isPureVirtual(Method) != 0 && !Overrides.Contains(Key))
                    Pending.Add((Key, GetSpelling(Method.Spelling)));
            }
            var Next = new HashSet<string>(Overrides, StringComparer.Ordinal);
            foreach (var Method in Declared)
                Next.Add(MethodKey(Method));
            Type.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind == CXCursor_CXXBaseSpecifier)
                {
                    var Base = clang.getTypeDeclaration(clang.getCursorType(Child));
                    if (Base.Kind == CXCursor_ClassDecl || Base.Kind == CXCursor_StructDecl)
                        CollectPureVirtuals(Base, Next, Pending);
                }
                return CXChildVisit_Continue;
            }, default);
        }

        private static unsafe FSTypeScriptModule? ScanTypeScript(
            List<CXCursor> Markers, Dictionary<uint, CXCursor> Declarations,
            Dictionary<uint, CXCursor> Variables, Dictionary<uint, CXCursor> FunctionTargets,
            Dictionary<uint, FAnnotationOptions> ParsedOptions, byte[] Source,
            Dictionary<uint, uint> Expansions, List<FReflectedType> ReflectedTypes, CXTranslationUnit Unit)
        {
            var Types = new List<FSTSType>();
            var Functions = new List<FSTSFunction>();
            var StaticValues = new List<FSTSStaticValue>();
            var TypeCursors = new Dictionary<string, CXCursor>(StringComparer.Ordinal);

            foreach (var Marker in Markers)
            {
                string Annotation = GetSpelling(Marker.Spelling);
                uint Start = GetOffset(Marker.Extent.Start);
                ParsedOptions.TryGetValue(Start, out var Options);
                if (Options == null)
                    continue;
                if (Options.TSSubclassable && Annotation != "AGENT_CLASS")
                    return Error<FSTypeScriptModule>($"{HeaderPath(Marker)}: TSSubclassable is only valid on AGENT_CLASS");
                if (!Options.TSExport || Annotation is not ("AGENT_ENUM" or "AGENT_CLASS" or "AGENT_STRUCT"))
                    continue;
                uint Offset = GetDeclarationOffset(Marker, Source, Expansions, Declarations.Keys);
                if (!Declarations.TryGetValue(Offset, out var NativeType))
                    return Error<FSTypeScriptModule>($"{HeaderPath(Marker)}: missing type after {Annotation}");
                string NativeName = GetQualifiedName(NativeType, HeaderPath(Marker)) ?? "";
                if (NativeName.Length == 0)
                    return null;
                var Reflected = ReflectedTypes.FirstOrDefault(Type => Type.Name == NativeName);
                if (Reflected == null)
                    return Error<FSTypeScriptModule>($"{HeaderPath(Marker)}: missing reflected type {NativeName}");
                if (Reflected.Kind == "Struct" && !IsAggregateType(NativeType))
                    return Error<FSTypeScriptModule>($"{HeaderPath(Marker)}: TypeScript stage 2 structs must be aggregates");
                if (Reflected.Kind == "Class" && HasDeletedDestructor(NativeType))
                    return Error<FSTypeScriptModule>($"{HeaderPath(Marker)}: class '{NativeName}' has a deleted destructor and cannot be wrapped");
                if (Options.TSSubclassable && HasFinalAttribute(NativeType))
                    return Error<FSTypeScriptModule>($"{HeaderPath(Marker)}: TSSubclassable cannot be used on final class '{NativeName}'");
                if (Options.TSSubclassable && HasPrivateDestructor(NativeType))
                    return Error<FSTypeScriptModule>($"{HeaderPath(Marker)}: TSSubclassable class '{NativeName}' has a private destructor");
                string Name = Options.TSName ?? NativeName.Split("::")[^1];
                string Path = CombinePath(NativeNamespacePath(NativeName), Name);
                string Description = GetDocumentation(Encoding.UTF8.GetString(Source, 0, (int)GetOffset(Marker.Location)));
                Types.Add(new(NativeName, Name, Path, Reflected.Kind, Options.TSSubclassable, Description,
                    HeaderPath(Marker), [], [], [], [], Reflected.Values));
                TypeCursors[NativeName] = NativeType;
            }

            // 类型先全部入表，允许签名引用当前头后面的类型。
            var HandledMembers = new HashSet<uint>();
            foreach (var Type in Types)
            {
                var Cursor = TypeCursors[Type.NativeName];
                var Members = new List<CXCursor>();
                Cursor.VisitChildren((Child, _, _) =>
                {
                    Members.Add(Child);
                    return CXChildVisit_Continue;
                }, default);
                uint Begin = GetOffset(Cursor.Extent.Start), End = GetOffset(Cursor.Extent.End);
                foreach (var Marker in Markers.Where(Item => GetOffset(Item.Location) > Begin && GetOffset(Item.Location) < End))
                {
                    string Annotation = GetSpelling(Marker.Spelling);
                    uint MarkerStart = GetOffset(Marker.Extent.Start);
                    if (!ParsedOptions.TryGetValue(MarkerStart, out var Options) || !Options.TSExport)
                        continue;
                    if (Annotation is "AGENT_ENUM" or "AGENT_CLASS" or "AGENT_STRUCT" or "AGENT_GENERATED_BODY")
                        continue;
                    if (Members.Any(Member => Member.Kind is CXCursor_ClassDecl or CXCursor_StructDecl or CXCursor_EnumDecl &&
                        MarkerStart >= GetOffset(Member.Extent.Start) && MarkerStart < GetOffset(Member.Extent.End)))
                        continue;
                    uint MemberOffset = GetDeclarationOffset(Marker, Source, Expansions, Members.Select(Member => GetOffset(Member.Extent.Start)));
                    var Target = Members.FirstOrDefault(Member => GetOffset(Member.Extent.Start) == MemberOffset);
                    string Origin = HeaderPath(Marker);
                    string Description = GetDocumentation(Encoding.UTF8.GetString(Source, 0, (int)GetOffset(Marker.Location)));
                    string NativeMember = GetSpelling(Target.Spelling);
                    if (NativeMember.Length == 0)
                        return Error<FSTypeScriptModule>($"{Origin}: missing {Annotation} member");
                    HandledMembers.Add(MarkerStart);
                    string Name = Options.TSName ?? NativeMember;
                    string Path = CombinePath(Type.TSPath, Name);
                    string NativePath = Type.NativeName + "::" + NativeMember;
                    if (Annotation == "AGENT_PROPERTY" && Target.Kind is CXCursor_FieldDecl or CXCursor_VarDecl)
                    {
                        if (Type.Kind == "Struct" && Target.Kind == CXCursor_VarDecl)
                            return Error<FSTypeScriptModule>($"{Origin}: static struct fields are not supported in TypeScript stage 2");
                        if (Options.TSReadWrite && clang.isConstQualifiedType(clang.getCursorType(Target)) != 0)
                            return Error<FSTypeScriptModule>($"{Origin}: TSReadWrite cannot be used on const member {NativePath}");
                        var PropertyType = ClassifyTSType(clang.getCursorType(Target), false, Origin, Types);
                        if (PropertyType == null)
                            return null;
                        if (Target.Kind == CXCursor_VarDecl && PropertyType.IsReference)
                            return Error<FSTypeScriptModule>($"{Origin}: static reference value '{NativePath}' is not supported in TypeScript stage 2");
                        if (PropertyType.Kind == FTSTypeKind.Class && PropertyType.IsReference)
                            return Error<FSTypeScriptModule>($"{Origin}: class reference property '{NativePath}' is not supported in TypeScript stage 2");
                        if (Type.Kind == "Struct" && PropertyType.IsReference)
                            return Error<FSTypeScriptModule>($"{Origin}: struct reference property '{NativePath}' is not supported in TypeScript stage 2");
                        bool bConstant = Regex.IsMatch(Encoding.UTF8.GetString(Source,
                            (int)GetOffset(Target.Extent.Start), (int)(GetOffset(Target.Extent.End) - GetOffset(Target.Extent.Start))), @"\bconstexpr\b");
                        Type.Properties.Add(new(NativeMember, Name, Path, NativePath, PropertyType,
                            Options.TSReadOnly, Target.Kind == CXCursor_VarDecl, Description, Origin, bConstant));
                    }
                    else if (Annotation == "AGENT_FUNCTION" && Target.Kind == CXCursor_CXXMethod)
                    {
                        bool bStatic = clang.CXXMethod_isStatic(Target) != 0;
                        bool bVirtual = clang.CXXMethod_isVirtual(Target) != 0;
                        bool bPureVirtual = clang.CXXMethod_isPureVirtual(Target) != 0;
                        bool bFinal = HasFinalAttribute(Target);
                        if (Type.Kind == "Struct")
                            return Error<FSTypeScriptModule>($"{Origin}: struct methods are not supported in TypeScript stage 2");
                        if (Options.TSOverride)
                        {
                            if (bStatic)
                                return Error<FSTypeScriptModule>($"{Origin}: TSOverride requires a non-static virtual method");
                            if (!bVirtual)
                                return Error<FSTypeScriptModule>($"{Origin}: TSOverride requires a virtual method");
                            if (bFinal)
                                return Error<FSTypeScriptModule>($"{Origin}: TSOverride cannot be used on a final method");
                            var Spec = ExceptionSpecification(Target);
                            if (Spec is CXCursor_ExceptionSpecificationKind.CXCursor_ExceptionSpecificationKind_BasicNoexcept or
                                CXCursor_ExceptionSpecificationKind.CXCursor_ExceptionSpecificationKind_NoThrow or
                                CXCursor_ExceptionSpecificationKind.CXCursor_ExceptionSpecificationKind_DynamicNone)
                                return Error<FSTypeScriptModule>($"{Origin}: TSOverride methods with non-throwing exception specifications are not supported in TypeScript stage 3");
                            if (Spec == CXCursor_ExceptionSpecificationKind.CXCursor_ExceptionSpecificationKind_ComputedNoexcept)
                            {
                                string? Expression = ComputedNoexceptExpression(Target, Unit);
                                if (Expression is "true" or "1")
                                    return Error<FSTypeScriptModule>($"{Origin}: TSOverride methods with non-throwing exception specifications are not supported in TypeScript stage 3");
                                if (Expression is not ("false" or "0"))
                                    return Error<FSTypeScriptModule>($"{Origin}: TSOverride methods with computed noexcept specifications other than noexcept(false) are not supported in TypeScript stage 3");
                            }
                            else if (Spec != CXCursor_ExceptionSpecificationKind.CXCursor_ExceptionSpecificationKind_None)
                                return Error<FSTypeScriptModule>($"{Origin}: TSOverride methods with exception specifications are not supported in TypeScript stage 3");
                            if (!Type.Subclassable)
                                return Error<FSTypeScriptModule>($"{Origin}: TSOverride requires TSSubclassable on the class");
                        }
                        if (bPureVirtual && Type.Subclassable && !Options.TSOverride)
                            return Error<FSTypeScriptModule>($"{Origin}: TSSubclassable class pure virtual method '{NativeMember}' must be marked AGENT_FUNCTION(TSExport, TSOverride)");
                        if (clang.Cursor_isVariadic(Target) != 0)
                            return Error<FSTypeScriptModule>($"{Origin}: variadic methods are not supported");
                        if (Options.TSOverride)
                        {
                            for (uint Index = 0; Index < clang.Cursor_getNumArguments(Target); ++Index)
                            {
                                var ArgumentType = Canonical(clang.getCursorType(clang.Cursor_getArgument(Target, Index)));
                                if (ArgumentType.StartsWith("std::unique_ptr<", StringComparison.Ordinal))
                                    return Error<FSTypeScriptModule>($"{Origin}: std::unique_ptr parameters are not supported for TSOverride methods in TypeScript stage 3");
                            }
                        }
                        var RefQualifier = clang.Type_getCXXRefQualifier(clang.getCursorType(Target));
                        if (RefQualifier == CXRefQualifierKind.CXRefQualifier_RValue)
                            return Error<FSTypeScriptModule>($"{Origin}: rvalue-qualified methods are not supported");
                        var Parameters = ReadTSParameters(Target, Origin, Types);
                        if (Parameters == null)
                            return null;
                        var ReturnType = ReadTSReturn(Target, Origin, Types);
                        if (ReturnType == null)
                            return null;
                        if (Options.TSOverride && ReturnType.Expected)
                            return Error<FSTypeScriptModule>($"{Origin}: std::expected return values are not supported for TSOverride methods in TypeScript stage 3");
                        if (Options.TSOverride && ReturnType.UniquePtr)
                            return Error<FSTypeScriptModule>($"{Origin}: std::unique_ptr return values are not supported for TSOverride methods in TypeScript stage 3");
                        if (!bStatic && ReturnType.UniquePtr)
                            return Error<FSTypeScriptModule>($"{Origin}: instance methods returning std::unique_ptr are not supported in TypeScript stage 2 (std::any cannot hold move-only results); use a free function or static member");
                        if (!bStatic && ReturnType.Kind == FTSTypeKind.Class && ReturnType.IsReference)
                            return Error<FSTypeScriptModule>($"{Origin}: member methods returning class references are not supported in TypeScript stage 2 (object identity/lifetime)");
                        if (Options.TSOverride && ReturnType.IsReference)
                            return Error<FSTypeScriptModule>($"{Origin}: TSOverride methods returning non-class references are not supported in TypeScript stage 3");
                        int Defaults = CountDefaults(Target, Source);
                        var DefaultValues = Defaults == 0 ? [] : LiteralDefaults(Target, Defaults, Source);
                        if (DefaultValues == null)
                            return Error<FSTypeScriptModule>($"{Origin}: TypeScript method defaults must be literals");
                        for (int Index = Parameters.Count - Defaults; Index < Parameters.Count; ++Index)
                            Parameters[Index] = Parameters[Index] with { Optional = true };
                        Type.Methods.Add(new(NativeMember, Name, Path, NativePath,
                            GetSpelling(clang.getCursorType(Target).Spelling), ReturnType, Parameters,
                            Defaults, DefaultValues, bStatic, Options.TSOverride, Description, Origin,
                            Const: clang.CXXMethod_isConst(Target) != 0,
                            PureVirtual: bPureVirtual && Options.TSOverride,
                            LValueQualified: RefQualifier == CXRefQualifierKind.CXRefQualifier_LValue));
                    }
                    else if (Annotation == "AGENT_CONSTRUCTOR" && Target.Kind == CXCursor_Constructor)
                    {
                        if (Type.Kind == "Struct")
                            return Error<FSTypeScriptModule>($"{Origin}: struct constructors are not supported; use an aggregate literal");
                        bool bAbstract = clang.CXXRecord_isAbstract(TypeCursors[Type.NativeName]) != 0;
                        if (bAbstract && !Type.Subclassable)
                            return Error<FSTypeScriptModule>($"{Origin}: abstract class '{Type.NativeName}' cannot expose a TypeScript constructor");
                        if (clang.CXXMethod_isDeleted(Target) != 0)
                            return Error<FSTypeScriptModule>($"{Origin}: deleted constructor cannot be exported to TypeScript");
                        var Access = clang.getCXXAccessSpecifier(Target);
                        if (Access == CX_CXXAccessSpecifier.CX_CXXPrivate)
                            return Error<FSTypeScriptModule>($"{Origin}: private constructors cannot be exported to TypeScript");
                        bool bProtected = Access == CX_CXXAccessSpecifier.CX_CXXProtected ||
                            (Type.Subclassable && bAbstract);
                        if (bProtected && !Type.Subclassable)
                            return Error<FSTypeScriptModule>($"{Origin}: protected constructors require TSSubclassable");
                        if (clang.Cursor_isVariadic(Target) != 0)
                            return Error<FSTypeScriptModule>($"{Origin}: variadic constructors are not supported");
                        var Parameters = ReadTSParameters(Target, Origin, Types);
                        if (Parameters == null)
                            return null;
                        int Defaults = CountDefaults(Target, Source);
                        string[]? DefaultValues = Defaults == 0 ? [] : LiteralDefaults(Target, Defaults, Source);
                        if (DefaultValues == null)
                        {
                            if (Type.Subclassable)
                                return Error<FSTypeScriptModule>($"{Origin}: TypeScript subclassable constructor defaults must be literals");
                            DefaultValues = [];
                        }
                        for (int Index = Parameters.Count - Defaults; Index < Parameters.Count; ++Index)
                            Parameters[Index] = Parameters[Index] with { Optional = true };
                        Type.Constructors.Add(new(GetSpelling(Target.DisplayName), Parameters, Defaults, Origin, DefaultValues, bProtected));
                    }
                    else
                    {
                        return Error<FSTypeScriptModule>($"{Origin}: misplaced {Annotation}");
                    }
                }
            }

            foreach (var Type in Types.Where(Type => Type.Subclassable))
            {
                if (Type.Constructors.Count == 0)
                    return Error<FSTypeScriptModule>($"{Type.Origin}: TSSubclassable class '{Type.NativeName}' requires an exported AGENT_CONSTRUCTOR(TSExport)");
                // TypeScript 不允许同一构造器重载组混用 public/protected；存在 protected 时保守地整组按 protected 开放给 super()。
                if (Type.Constructors.Any(Constructor => Constructor.Protected) &&
                    Type.Constructors.Any(Constructor => !Constructor.Protected))
                    for (int Index = 0; Index < Type.Constructors.Count; ++Index)
                        Type.Constructors[Index] = Type.Constructors[Index] with { Protected = true };
                var Pending = new List<(string Key, string Name)>();
                CollectPureVirtuals(TypeCursors[Type.NativeName], new HashSet<string>(StringComparer.Ordinal), Pending);
                foreach (var (Key, Name) in Pending)
                {
                    if (!Type.Methods.Any(Method => Method.Override && MethodMetadataKey(Method) == Key))
                        return Error<FSTypeScriptModule>($"{Type.Origin}: TSSubclassable class '{Type.NativeName}' has pure virtual method '{Name}' that must be declared with AGENT_FUNCTION(TSExport, TSOverride)");
                }
            }

            // 命名空间/全局变量，以及不属于 TS 类型的成员都不允许静默遗漏。
            foreach (var Marker in Markers)
            {
                string Annotation = GetSpelling(Marker.Spelling);
                uint Start = GetOffset(Marker.Extent.Start);
                if (!ParsedOptions.TryGetValue(Start, out var Options) || !Options.TSExport)
                    continue;
                string Origin = HeaderPath(Marker);
                if (Annotation == "AGENT_FUNCTION")
                {
                    if (!FunctionTargets.TryGetValue(Start, out var Function))
                        return Error<FSTypeScriptModule>($"{Origin}: missing function after AGENT_FUNCTION");
                    var Parent = clang.getCursorSemanticParent(Function);
                    if (Parent.Kind is CXCursor_ClassDecl or CXCursor_StructDecl)
                    {
                        string Owner = GetQualifiedName(Parent, Origin) ?? "";
                        if (!Types.Any(Type => Type.NativeName == Owner))
                            return Error<FSTypeScriptModule>($"{Origin}: TS member requires TSExport on {Owner}");
                        continue;
                    }
                    string NativeName = GetQualifiedName(Function, Origin) ?? "";
                    if (NativeName.Length == 0)
                        return null;
                    if (clang.Cursor_isVariadic(Function) != 0)
                        return Error<FSTypeScriptModule>($"{Origin}: variadic functions are not supported");
                    if (Options.TSOverride)
                        return Error<FSTypeScriptModule>($"{Origin}: TSOverride is only valid on member methods");
                    string Name = Options.TSName ?? GetSpelling(Function.Spelling);
                    string Path = CombinePath(NamespacePath(Function), Name);
                    var Parameters = ReadTSParameters(Function, Origin, Types);
                    if (Parameters == null)
                        return null;
                    var ReturnType = ReadTSReturn(Function, Origin, Types);
                    if (ReturnType == null)
                        return null;
                    int Defaults = CountDefaults(Function, Source);
                    var DefaultValues = Defaults == 0 ? [] : LiteralDefaults(Function, Defaults, Source);
                    if (DefaultValues == null)
                        return Error<FSTypeScriptModule>($"{Origin}: TypeScript function defaults must be literals");
                    for (int Index = Parameters.Count - Defaults; Index < Parameters.Count; ++Index)
                        Parameters[Index] = Parameters[Index] with { Optional = true };
                    Functions.Add(new(NativeName, Name, Path, GetSpelling(clang.getCursorType(Function).Spelling),
                        ReturnType, Parameters, Defaults, DefaultValues, false, null,
                        GetDocumentation(Encoding.UTF8.GetString(Source, 0, (int)GetOffset(Marker.Location))), Origin));
                    continue;
                }
                if (Annotation != "AGENT_PROPERTY")
                    continue;
                if (HandledMembers.Contains(Start))
                    continue;
                uint Offset = GetDeclarationOffset(Marker, Source, Expansions, Variables.Keys);
                if (!Variables.TryGetValue(Offset, out var Variable))
                    return Error<FSTypeScriptModule>($"{Origin}: expected a variable after AGENT_PROPERTY");
                var OwnerCursor = clang.getCursorSemanticParent(Variable);
                if (OwnerCursor.Kind is CXCursor_ClassDecl or CXCursor_StructDecl)
                {
                    string Owner = GetQualifiedName(OwnerCursor, Origin) ?? "";
                    return Error<FSTypeScriptModule>($"{Origin}: TS member requires TSExport on {Owner}");
                }
                string NativePath = GetQualifiedName(Variable, Origin) ?? "";
                if (NativePath.Length == 0)
                    return null;
                if (Options.TSReadWrite && clang.isConstQualifiedType(clang.getCursorType(Variable)) != 0)
                    return Error<FSTypeScriptModule>($"{Origin}: TSReadWrite cannot be used on const variable {NativePath}");
                var VariableType = ClassifyTSType(clang.getCursorType(Variable), false, Origin, Types);
                if (VariableType == null)
                    return null;
                if (VariableType.Kind == FTSTypeKind.Class && VariableType.IsReference)
                    return Error<FSTypeScriptModule>($"{Origin}: class reference property/value '{NativePath}' is not supported in TypeScript stage 2");
                if (VariableType.IsReference)
                    return Error<FSTypeScriptModule>($"{Origin}: static reference value '{NativePath}' is not supported in TypeScript stage 2");
                string NativeVariable = GetSpelling(Variable.Spelling);
                string VariableName = Options.TSName ?? NativeVariable;
                string VariablePath = CombinePath(NamespacePath(Variable), VariableName);
                string OwnerName = NativePath.EndsWith("::" + NativeVariable, StringComparison.Ordinal)
                    ? NativePath[..^(NativeVariable.Length + 2)] : "";
                bool bConstant = Regex.IsMatch(Encoding.UTF8.GetString(Source,
                    (int)GetOffset(Variable.Extent.Start), (int)(GetOffset(Variable.Extent.End) - GetOffset(Variable.Extent.Start))), @"\bconstexpr\b");
                StaticValues.Add(new(NativeVariable, VariableName, VariablePath, NativePath, OwnerName,
                    VariableType, Options.TSReadOnly,
                    GetDocumentation(Encoding.UTF8.GetString(Source, 0, (int)GetOffset(Marker.Location))), Origin, bConstant));
            }

            // 静态成员也进入 Function/StaticValue，便于 NAPI 挂到类构造函数对象。
            foreach (var Type in Types)
            {
                foreach (var Method in Type.Methods.Where(Method => Method.Static).ToArray())
                {
                    Functions.Add(new(Method.NativePath, Method.Name, Method.TSPath, Method.Signature,
                        Method.ReturnType, Method.Parameters, Method.Defaults, Method.DefaultValues, true, Type.NativeName,
                        Method.Description, Method.Origin, Type.TSPath));
                    Type.Methods.Remove(Method);
                }
                StaticValues.AddRange(Type.AllStaticValues);
            }

            return new FSTypeScriptModule(Types, Functions, StaticValues);
        }

        private static unsafe string HeaderPath(CXCursor Cursor)
        {
            var Location = Cursor.Location;
            Location.GetFileLocation(out var File, out uint Line, out _, out _);
            return $"{GetSpelling(clang.getFileName(File))}:{Line}";
        }

        public static bool ValidateTypeScriptModule(FSTypeScriptModule Module)
        {
            var Exports = new List<(string Path, string Origin, string Kind)>();
            Exports.AddRange(Module.Types.Select(Type => (Type.TSPath, Type.Origin, "type")));
            Exports.AddRange(Module.Functions.Select(Function => (Function.TSPath, Function.Origin, "function")));
            Exports.AddRange(Module.StaticValues.Select(Value => (Value.TSPath, Value.Origin, "static value")));
            bool ValidPath(string Path, string Origin)
            {
                foreach (string Segment in Path.Split('.'))
                {
                    if (!IsTSIdentifier(Segment))
                        return Diagnostic($"{Origin}: invalid TypeScript identifier or namespace segment '{Segment}' in '{Path}'");
                }
                return true;
            }
            foreach (var Export in Exports)
                if (!ValidPath(Export.Path, Export.Origin)) return false;
            foreach (var Type in Module.Types)
            {
                foreach (var Property in Type.Properties)
                    if (!ValidPath(Property.TSPath, Property.Origin)) return false;
                foreach (var Method in Type.Methods)
                    if (!ValidPath(Method.TSPath, Method.Origin)) return false;
            }
            foreach (var Group in Exports.GroupBy(Export => Export.Path, StringComparer.Ordinal))
            {
                if (Group.Count() > 1)
                    return Diagnostic($"{Group.First().Origin}: duplicate TypeScript export '{Group.Key}': " +
                        string.Join(", ", Group.Select(Export => Export.Kind)));
            }
            foreach (var Type in Module.Types.Where(Type => Type.Kind == "Class"))
            {
                int Dot = Type.TSPath.LastIndexOf('.');
                string ReadOnlyPath = (Dot < 0 ? "" : Type.TSPath[..Dot] + ".") + "ReadOnly" + Type.Name;
                if (Exports.Any(Export => Export.Path == ReadOnlyPath && Export.Kind != "function"))
                    return Diagnostic($"{Type.Origin}: TypeScript export '{ReadOnlyPath}' conflicts with read-only view of '{Type.TSPath}'");
            }
            foreach (var Type in Module.Types.Where(Type => Type.Kind == "Class"))
            {
                foreach (var Member in Type.Properties.Select(Property => Property.Name)
                    .Concat(Type.Methods.Select(Method => Method.Name)))
                {
                    if (Member is "dispose" or "constructor")
                        return Diagnostic($"{Type.Origin}: TypeScript class member name '{Member}' is reserved by the runtime wrapper");
                }
                foreach (var Function in Module.Functions.Where(Function => Function.StaticMethod && Function.OwnerNativeName == Type.NativeName))
                {
                    if (Function.Name is "dispose" or "constructor" or "prototype" or "length" or "name")
                        return Diagnostic($"{Function.Origin}: TypeScript static member name '{Function.Name}' is reserved by the runtime constructor");
                }
                foreach (var Value in Module.StaticValues.Where(Value => Value.NativeOwner == Type.NativeName))
                {
                    if (Value.Name is "dispose" or "constructor" or "prototype" or "length" or "name")
                        return Diagnostic($"{Value.Origin}: TypeScript static member name '{Value.Name}' is reserved by the runtime constructor");
                }
            }
            foreach (var Type in Module.Types)
            {
                var Members = Type.Properties.Select(Property => Property.TSPath)
                    .Concat(Type.Methods.Select(Method => Method.TSPath)).ToArray();
                foreach (var Group in Members.GroupBy(Path => Path, StringComparer.Ordinal))
                {
                    if (Group.Count() > 1)
                        return Diagnostic($"{Type.Origin}: duplicate TypeScript member '{Group.Key}'");
                }
            }
            var Registered = new Dictionary<string, FSTSType>(StringComparer.Ordinal);
            foreach (var Type in Module.Types)
            {
                if (!Registered.TryAdd(Type.NativeName, Type))
                    return Diagnostic($"{Type.Origin}: duplicate native TypeScript type '{Type.NativeName}'");
            }
            bool CheckType(FSType Type, string Origin)
            {
                if (Type.Kind is FTSTypeKind.Class or FTSTypeKind.Struct or FTSTypeKind.Enum)
                {
                    if (Type.NativeName == null || !Registered.ContainsKey(Type.NativeName))
                        return Diagnostic($"{Origin}: referenced type '{Type.NativeName}' is not registered for TypeScript");
                }
                foreach (var Child in new[] { Type.Element, Type.Key, Type.Value })
                {
                    if (Child != null && !CheckType(Child, Origin))
                        return false;
                }
                return true;
            }
            foreach (var Type in Module.Types)
            {
                foreach (var Property in Type.Properties)
                    if (!CheckType(Property.Type, Property.Origin)) return false;
                foreach (var Method in Type.Methods)
                {
                    if (!CheckType(Method.ReturnType, Method.Origin)) return false;
                    foreach (var Parameter in Method.Parameters)
                        if (!CheckType(Parameter.Type, Method.Origin)) return false;
                }
                foreach (var Constructor in Type.Constructors)
                    foreach (var Parameter in Constructor.Parameters)
                        if (!CheckType(Parameter.Type, Constructor.Origin)) return false;
            }
            foreach (var Function in Module.Functions)
            {
                if (!CheckType(Function.ReturnType, Function.Origin)) return false;
                foreach (var Parameter in Function.Parameters)
                    if (!CheckType(Parameter.Type, Function.Origin)) return false;
            }
            foreach (var Value in Module.StaticValues)
                if (!CheckType(Value.Type, Value.Origin)) return false;

            // 标量导出不能与命名空间/类静态成员共用同一路径。
            foreach (var Left in Exports)
            foreach (var Right in Exports)
            {
                if (Left.Path == Right.Path || !Right.Path.StartsWith(Left.Path + ".", StringComparison.Ordinal))
                    continue;
                bool bTypePrefix = Module.Types.Any(Type => Type.TSPath == Left.Path &&
                    (Module.Functions.Any(Function => Function.TSPath == Right.Path) ||
                     Module.StaticValues.Any(Value => Value.TSPath == Right.Path)));
                if (!bTypePrefix)
                    return Diagnostic($"{Right.Origin}: TypeScript export '{Right.Path}' conflicts with export '{Left.Path}'");
            }
            return true;
        }
    }
}
