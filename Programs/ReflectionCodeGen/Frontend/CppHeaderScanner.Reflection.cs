using System.Collections.Immutable;
using ClangSharp.Interop;
using static ClangSharp.Interop.CXCursorKind;
using static ClangSharp.Interop.CXChildVisitResult;

namespace AgentEngine.ReflectionCodeGen
{
    internal static partial class CppHeaderScanner
    {
        /// <summary>将宏与紧随其后的声明按 UTF-8 字节偏移匹配，避免中文注释导致位置偏移。</summary>
        private static uint GetDeclarationOffset(CXCursor Marker, byte[] Source,
            Dictionary<uint, uint> Expansions, IEnumerable<uint> Starts)
        {
            uint Offset = GetOffset(Marker.Extent.End);
            while (Offset < Source.Length)
            {
                if (Starts.Contains(Offset))
                {
                    break;
                }
                if (Expansions.TryGetValue(Offset, out uint End) && End > Offset)
                {
                    Offset = End;
                    continue;
                }
                var Remaining = Source.AsSpan((int)Offset);
                if (char.IsWhiteSpace((char)Source[Offset]))
                {
                    ++Offset;
                    continue;
                }
                int Length = Remaining.StartsWith("//"u8) ? Remaining.IndexOf((byte)'\n') :
                    Remaining.StartsWith("/*"u8) ? Remaining.IndexOf("*/"u8) + 2 :
                    Remaining.StartsWith("[["u8) ? Remaining.IndexOf("]]"u8) + 2 : 0;
                if (Length <= 0)
                {
                    break;
                }
                Offset += (uint)Length;
            }
            return Offset;
        }

        private static uint GetLine(CXCursor Cursor)
        {
            Cursor.Location.GetFileLocation(out _, out uint Line, out _, out _);
            return Line;
        }

        /// <summary>用规范化类型消除别名和命名空间差异，显式选择标记的那一个重载。</summary>
        private static string GetMethodPointerType(CXCursor Method, string Owner)
        {
            string Result = GetSpelling(clang.getCanonicalType(clang.getCursorResultType(Method)).Spelling);
            var Parameters = new List<string>();
            for (uint Index = 0; Index < clang.Cursor_getNumArguments(Method); ++Index)
            {
                var Argument = clang.Cursor_getArgument(Method, Index);
                Parameters.Add(GetSpelling(clang.getCanonicalType(clang.getCursorType(Argument)).Spelling));
            }
            if (clang.CXXMethod_isStatic(Method) != 0)
            {
                return $"std::type_identity_t<{Result}> (*)({string.Join(", ", Parameters)})";
            }
            string Qualifier = clang.CXXMethod_isConst(Method) != 0 ? " const" : "";
            var Ref = clang.Type_getCXXRefQualifier(clang.getCursorType(Method));
            if (Ref == CXRefQualifierKind.CXRefQualifier_LValue)
            {
                Qualifier += " &";
            }
            return $"std::type_identity_t<{Result}> (::{Owner}::*)({string.Join(", ", Parameters)}){Qualifier}";
        }

        /// <summary>找到参数文本中顶层默认实参的 '='；类型中的模板实参和括号表达式不算。</summary>
        private static int DefaultAssignIndex(string Text)
        {
            int Paren = 0, Bracket = 0, Brace = 0, Angle = 0;
            bool bQuoted = false, bEscaped = false;
            char Quote = '\0';
            for (int Index = 0; Index < Text.Length; ++Index)
            {
                char Character = Text[Index];
                if (bQuoted)
                {
                    if (bEscaped)
                        bEscaped = false;
                    else if (Character == '\\')
                        bEscaped = true;
                    else if (Character == Quote)
                        bQuoted = false;
                    continue;
                }
                if (Character is '"' or '\'')
                {
                    bQuoted = true;
                    Quote = Character;
                    continue;
                }
                switch (Character)
                {
                    case '(': ++Paren; break;
                    case ')': --Paren; break;
                    case '[': ++Bracket; break;
                    case ']': --Bracket; break;
                    case '{': ++Brace; break;
                    case '}': --Brace; break;
                    case '<': ++Angle; break;
                    case '>': if (Angle > 0) --Angle; break;
                    case '=':
                        if (Paren == 0 && Bracket == 0 && Brace == 0 && Angle == 0 &&
                            (Index + 1 >= Text.Length || Text[Index + 1] != '=') &&
                            (Index == 0 || Text[Index - 1] is not ('=' or '!' or '<' or '>')))
                        {
                            return Index;
                        }
                        break;
                }
            }
            return -1;
        }

        // 同名重载省略参数后可能改选另一声明。只为能安全重放的字面量生成精确调用。
        private static string[]? LiteralDefaults(CXCursor Target, int Count, byte[] Source)
        {
            var Values = new List<string>();
            int Total = clang.Cursor_getNumArguments(Target);
            for (int Index = Total - Count; Index < Total; ++Index)
            {
                var Range = clang.Cursor_getArgument(Target, (uint)Index).Extent;
                int Start = (int)GetOffset(Range.Start);
                string Text = System.Text.Encoding.UTF8.GetString(Source, Start, (int)GetOffset(Range.End) - Start);
                int Equal = DefaultAssignIndex(Text);
                string Value = Equal < 0 ? "" : Text[(Equal + 1)..].Trim();
                if (Equal < 0 || !System.Text.RegularExpressions.Regex.IsMatch(Value,
                    """^(?:true|false|nullptr|\{\}|[+-]?[0-9]+(?:[.][0-9]+)?[fFlLuU]*|"[^"\\]*")$"""))
                {
                    return null;
                }
                Values.Add(Value);
            }
            return Values.ToArray();
        }

        private static int CountDefaults(CXCursor Target, byte[] Source)
        {
            int Defaults = 0;
            // 模板实参也会作为参数节点的表达式子节点出现；按源码顶层 '=' 判断默认实参。
            for (int Index = clang.Cursor_getNumArguments(Target) - 1; Index >= 0; --Index)
            {
                var Range = clang.Cursor_getArgument(Target, (uint)Index).Extent;
                int Start = (int)GetOffset(Range.Start), End = (int)GetOffset(Range.End);
                if (Start < 0 || End <= Start || End > Source.Length)
                    break;
                string Text = System.Text.Encoding.UTF8.GetString(Source, Start, End - Start);
                if (DefaultAssignIndex(Text) < 0)
                    break;
                ++Defaults;
            }
            return Defaults;
        }

        /// <summary>枚举收集所有枚举项，类和结构体仅收集显式标记的成员。</summary>
        private static unsafe FReflectedType? ReadType(CXCursor NativeType, string Macro, List<CXCursor> Markers,
                                            byte[] Source, string Origin, bool bHasHeader, Dictionary<uint, uint> Expansions,
                                            DiagnosticBag Diagnostics)
        {
            var Kind = (Macro, NativeType.Kind) switch
            {
                ("AGENT_CLASS", CXCursor_ClassDecl) => "Class",
                ("AGENT_STRUCT", CXCursor_StructDecl) => "Struct",
                ("AGENT_ENUM", CXCursor_EnumDecl) => "Enum",
                ("AGENT_INTERFACE", CXCursor_ClassDecl) => "Class",
                ("AGENT_INTERFACE", CXCursor_StructDecl) => "Class",
                _ => null
            };
            if (Kind == null)
            {
                return ErrorReflection<FReflectedType>(Diagnostics, Origin, $"incompatible {Macro} declaration");
            }

            var Name = GetQualifiedName(NativeType, Origin, Diagnostics);
            if (Name == null)
            {
                return null;
            }

            if (clang.isCursorDefinition(NativeType) == 0)
            {
                return ErrorReflection<FReflectedType>(Diagnostics, Origin, $"expected a definition for {Name}");
            }

            var Members = new List<CXCursor>();
            NativeType.VisitChildren((Child, _, _) =>
            {
                Members.Add(Child);
                return CXChildVisit_Continue;
            }, default);

            if (Macro == "AGENT_INTERFACE")
            {
                foreach (var Member in Members)
                {
                    if (Member.Kind == CXCursor_FieldDecl &&
                        clang.Cursor_getStorageClass(Member) != CX_StorageClass.CX_SC_Static)
                    {
                        return ErrorReflection<FReflectedType>(Diagnostics, Origin,
                            $"AGENT_INTERFACE '{Name}' cannot declare non-static data member '{GetSpelling(Member.Spelling)}'",
                            DiagnosticCodes.InvalidTypeScriptInterface);
                    }
                    if (Member.Kind == CXCursor_CXXMethod &&
                        clang.CXXMethod_isStatic(Member) == 0 &&
                        clang.CXXMethod_isPureVirtual(Member) == 0)
                    {
                        return ErrorReflection<FReflectedType>(Diagnostics, Origin,
                            $"AGENT_INTERFACE '{Name}' method '{GetSpelling(Member.Spelling)}' must be pure virtual",
                            DiagnosticCodes.InvalidTypeScriptInterface);
                    }
                }
                foreach (var BaseSpecifier in Members.Where(Member => Member.Kind == CXCursor_CXXBaseSpecifier))
                {
                    var Base = clang.getTypeDeclaration(clang.getCursorType(BaseSpecifier));
                    if (Base.Kind is CXCursor_ClassDecl or CXCursor_StructDecl &&
                        HasForbiddenInterfaceBaseMembers(Base, new HashSet<CXCursor>()))
                    {
                        return ErrorReflection<FReflectedType>(Diagnostics, Origin,
                            $"AGENT_INTERFACE '{Name}' cannot inherit data members or non-pure methods from base '{GetSpelling(Base.Spelling)}'",
                            DiagnosticCodes.InvalidTypeScriptInterface);
                    }
                }
                // 接口继承接口时析构函数由基类隐式保持虚语义，不必在派生接口重复声明。
                if (!HasVirtualDestructor(NativeType))
                {
                    return ErrorReflection<FReflectedType>(Diagnostics, Origin,
                        $"AGENT_INTERFACE '{Name}' requires an accessible virtual destructor",
                        DiagnosticCodes.InvalidTypeScriptInterface);
                }
            }

            // 保留声明顺序。每条直接继承边由生成代码完成真实的 C++ 指针调整。
            var Bases = Members.Where(Member => Member.Kind == CXCursor_CXXBaseSpecifier)
                .Select(Member => GetSpelling(clang.getCanonicalType(clang.getCursorType(Member)).Spelling))
                .ToArray();
            var VirtualBases = Members.Where(Member => Member.Kind == CXCursor_CXXBaseSpecifier &&
                    clang.isVirtualBase(Member) != 0)
                .Select(Member => GetSpelling(clang.getCanonicalType(clang.getCursorType(Member)).Spelling))
                .ToArray();

            var Fields = new List<FReflectedProperty>();
            var Methods = new List<FMethod>();
            var Constructors = new List<FConstructor>();
            var Values = new List<FEnumValue>();
            uint BodyLine = 0;
            if (Kind == "Enum")
            {
                var Underlying = clang.getCanonicalType(clang.getEnumDeclIntegerType(NativeType)).kind;
                bool bIsUnsigned = Underlying is CXTypeKind.CXType_UChar or CXTypeKind.CXType_UShort
                    or CXTypeKind.CXType_UInt or CXTypeKind.CXType_ULong or CXTypeKind.CXType_ULongLong;
                foreach (var Item in Members.Where(Candidate => Candidate.Kind == CXCursor_EnumConstantDecl))
                {
                    string Value = bIsUnsigned ? clang.getEnumConstantDeclUnsignedValue(Item).ToString()
                                            : clang.getEnumConstantDeclValue(Item).ToString();
                    Values.Add(new FEnumValue(GetSpelling(Item.Spelling), Value));
                }
            }
            uint Begin = GetOffset(NativeType.Extent.Start), End = GetOffset(NativeType.Extent.End);
            foreach (var Marker in Markers.Where(Member => GetOffset(Member.Location) > Begin && GetOffset(Member.Location) < End))
            {
                try
                {
                if (Members.Any(Member => Member.Kind is CXCursor_ClassDecl or CXCursor_StructDecl or CXCursor_EnumDecl &&
                    GetOffset(Marker.Location) >= GetOffset(Member.Extent.Start) &&
                    GetOffset(Marker.Location) < GetOffset(Member.Extent.End)))
                {
                    continue;
                }
                string Annotation = GetSpelling(Marker.Spelling);
                if (Annotation == "AGENT_GENERATED_BODY")
                {
                    if (BodyLine != 0 || !bHasHeader)
                    {
                        return ErrorReflection<FReflectedType>(Diagnostics, Origin, $"duplicate body or missing BODY_HEADERS entry");
                    }

                    BodyLine = GetLine(Marker);
                    continue;
                }
                uint StartOffset = GetDeclarationOffset(Marker, Source, Expansions, Members.Select(Member => GetOffset(Member.Extent.Start)));
                var Target = Members.FirstOrDefault(Member => GetOffset(Member.Extent.Start) == StartOffset);
                if (Annotation is "AGENT_ENUM" or "AGENT_CLASS" or "AGENT_STRUCT" or "AGENT_INTERFACE")
                {
                    continue;
                }
                if (Target.Kind is CXCursor_FieldDecl or CXCursor_VarDecl or CXCursor_CXXMethod or CXCursor_Constructor &&
                    clang.getCXXAccessSpecifier(Target) is CX_CXXAccessSpecifier.CX_CXXPrivate or CX_CXXAccessSpecifier.CX_CXXProtected &&
                    BodyLine == 0)
                {
                    return ErrorReflection<FReflectedType>(Diagnostics, Origin, $"non-public member at line {GetLine(Marker)} requires AGENT_GENERATED_BODY() before members");
                }

                string Description = DocCommentParser.Parse(System.Text.Encoding.UTF8.GetString(Source, 0, (int)GetOffset(Marker.Location)));
                if (Annotation == "AGENT_PROPERTY" && Target.Kind is CXCursor_FieldDecl or CXCursor_VarDecl)
                {
                    // ReadOnly 是宿主对脚本和运行时反射的写入限制，原生 const 由 C++ 模板检查。
                    int Start = (int)GetOffset(Marker.Extent.Start);
                    int Length = (int)GetOffset(Marker.Extent.End) - Start;
                    string Options = System.Text.Encoding.UTF8.GetString(Source, Start, Length);
                    bool bReadOnly = System.Text.RegularExpressions.Regex.IsMatch(Options, @"\bReadOnly\b");
                    string Content = Options[(Options.IndexOf('(') + 1)..^1].Trim();
                    string MemberOrigin = HeaderPath(Marker);
                    var TSOptions = MacroAttributeParser.Parse("AGENT_PROPERTY", Content, Diagnostics,
                        SourceLocation.FromOrigin(MemberOrigin));
                    if (TSOptions == null)
                        continue;
                    Fields.Add(new FReflectedProperty(GetSpelling(Target.Spelling),
                        GetSpelling(clang.getCursorType(Target).Spelling), bReadOnly, Description));
                }
                else if (Annotation == "AGENT_CONSTRUCTOR" && Target.Kind == CXCursor_Constructor)
                {
                    var Parameters = new List<string>();
                    for (uint Index = 0; Index < clang.Cursor_getNumArguments(Target); ++Index)
                    {
                        var Argument = clang.Cursor_getArgument(Target, Index);
                        Parameters.Add(GetSpelling(clang.getCanonicalType(clang.getCursorType(Argument)).Spelling));
                    }
                    int Defaults = CountDefaults(Target, Source);
                    bool bMultiple = Members.Count(Member => Member.Kind == CXCursor_Constructor) > 1;
                    var ValuesForCall = bMultiple ? LiteralDefaults(Target, Defaults, Source) : [];
                    if (ValuesForCall == null)
                    {
                        return ErrorReflection<FReflectedType>(Diagnostics, Origin, $"overloaded constructor requires literal defaults");
                    }
                    Constructors.Add(new FConstructor(GetSpelling(Target.DisplayName), [.. Parameters], Defaults, [.. ValuesForCall]));
                }
                else if (Annotation == "AGENT_FUNCTION" && Target.Kind == CXCursor_CXXMethod)
                {
                    string MethodName = GetSpelling(Target.Spelling);
                    bool bStatic = clang.CXXMethod_isStatic(Target) != 0;
                    int Defaults = CountDefaults(Target, Source);
                    // 未标记的同名方法也会影响 C++ 取地址，但不会进入运行时重载集。
                    bool bOverloaded = Members.Count(Member => Member.Kind is CXCursor_CXXMethod or CXCursor_FunctionTemplate &&
                        GetSpelling(Member.Spelling) == MethodName) > 1;
                    if (clang.Type_getCXXRefQualifier(clang.getCursorType(Target)) == CXRefQualifierKind.CXRefQualifier_RValue)
                    {
                        return ErrorReflection<FReflectedType>(Diagnostics, Origin, $"rvalue-qualified method {MethodName} requires ownership transfer");
                    }
                    if (GetSpelling(clang.getCursorType(Target).Spelling).Contains("volatile", StringComparison.Ordinal))
                    {
                        return ErrorReflection<FReflectedType>(Diagnostics, Origin, $"volatile-qualified method {MethodName} is not supported");
                    }
                    var ValuesForCall = bOverloaded ? LiteralDefaults(Target, Defaults, Source) : [];
                    if (ValuesForCall == null)
                    {
                        return ErrorReflection<FReflectedType>(Diagnostics, Origin, $"overloaded method {MethodName} requires literal defaults");
                    }
                    Methods.Add(new FMethod(MethodName, GetSpelling(clang.getCursorType(Target).Spelling),
                        bOverloaded ? GetMethodPointerType(Target, Name) : null, bStatic, Defaults, [.. ValuesForCall], clang.Cursor_getNumArguments(Target), Description));
                }
                else
                {
                    return ErrorReflection<FReflectedType>(Diagnostics, Origin, $"misplaced {Annotation} at line {GetLine(Marker)}");
                }
                }
                catch (DiagnosticAbort)
                {
                    continue;
                }
            }
            if (Bases.Length > 0 && BodyLine == 0)
            {
                return ErrorReflection<FReflectedType>(Diagnostics, Origin, $"derived type needs AGENT_GENERATED_BODY()");
            }
            if (Macro == "AGENT_INTERFACE" && Constructors.Count == 0 &&
                !Members.Any(Member => Member.Kind == CXCursor_Constructor) &&
                HasUsableDefaultConstructor(NativeType))
            {
                // 仅当 C++ 侧没有显式构造时才合成受保护默认签名；显式未导出构造不能凭空补默认构造。
                Constructors.Add(new FConstructor(Name.Split("::")[^1] + "()", [], 0, []));
            }

            return new(Name, Kind, BodyLine, [.. Bases], [.. Fields], [.. Methods], [.. Constructors], [.. Values], Origin,
                Macro == "AGENT_INTERFACE", [.. VirtualBases]);
        }

        private static unsafe bool HasForbiddenInterfaceBaseMembers(CXCursor Type, HashSet<CXCursor> Visited)
        {
            if (!Visited.Add(Type))
                return false;
            bool bForbidden = false;
            Type.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind == CXCursor_FieldDecl &&
                    clang.Cursor_getStorageClass(Child) != CX_StorageClass.CX_SC_Static)
                    bForbidden = true;
                else if (Child.Kind == CXCursor_CXXMethod &&
                    clang.CXXMethod_isStatic(Child) == 0 &&
                    clang.CXXMethod_isPureVirtual(Child) == 0)
                    bForbidden = true;
                else if (Child.Kind == CXCursor_CXXBaseSpecifier)
                {
                    var Base = clang.getTypeDeclaration(clang.getCursorType(Child));
                    if (Base.Kind is CXCursor_ClassDecl or CXCursor_StructDecl &&
                        HasForbiddenInterfaceBaseMembers(Base, Visited))
                        bForbidden = true;
                }
                return CXChildVisit_Continue;
            }, default);
            return bForbidden;
        }

        /// <summary>按参数名写入 @param 说明。同名标签保留第一次，空说明不覆盖。</summary>
        internal static void BindParameterDescriptions(List<FParameter> Parameters, FDocComment Comment)
        {
            var Descriptions = new Dictionary<string, string>(StringComparer.Ordinal);
            foreach (var Parameter in Comment.Parameters)
            {
                if (Parameter.Description.Length > 0)
                    Descriptions.TryAdd(Parameter.Name, Parameter.Description);
            }
            for (int Index = 0; Index < Parameters.Count; ++Index)
            {
                if (Descriptions.TryGetValue(Parameters[Index].Name, out string? Description))
                    Parameters[Index] = Parameters[Index] with { Description = Description };
            }
        }

        private static string? TryQualifiedName(CXCursor Cursor)
        {
            string Name = GetSpelling(Cursor.Spelling);
            if (Name.Length == 0)
                return null;
            var Parent = clang.getCursorSemanticParent(Cursor);
            while (Parent.Kind is CXCursor_Namespace or CXCursor_ClassDecl or CXCursor_StructDecl)
            {
                string Scope = GetSpelling(Parent.Spelling);
                if (Scope.Length == 0)
                    return null;
                Name = Scope + "::" + Name;
                Parent = clang.getCursorSemanticParent(Parent);
            }
            return Parent.Kind == CXCursor_TranslationUnit ? Name : null;
        }

        private static unsafe void CollectCliTypeNames(List<CXCursor> Markers, Dictionary<uint, CXCursor> Declarations,
            byte[] Source, Dictionary<uint, uint> Expansions, HashSet<string> Structs, HashSet<string> Enums)
        {
            foreach (var Marker in Markers)
            {
                string Annotation = GetSpelling(Marker.Spelling);
                if (Annotation is not ("AGENT_STRUCT" or "AGENT_ENUM"))
                    continue;
                if (!Declarations.TryGetValue(GetDeclarationOffset(Marker, Source, Expansions, Declarations.Keys), out var Native))
                    continue;
                string? Name = TryQualifiedName(Native);
                if (Name == null)
                    continue;
                if (Annotation == "AGENT_STRUCT" && Native.Kind == CXCursor_StructDecl)
                    Structs.Add(Name);
                else if (Annotation == "AGENT_ENUM" && Native.Kind == CXCursor_EnumDecl)
                    Enums.Add(Name);
            }
        }

        private static FCliShape UnsupportedShape(string NativeType, string Detail) =>
            new(FCliNodeKind.Unsupported, NativeType, Detail: Detail);

        private static unsafe FCliShape BuildCliShape(CXType Native, IReadOnlySet<string> Structs, IReadOnlySet<string> Enums,
            bool bInsideVariant = false, int Depth = 0)
        {
            if (!TryUnwrapValueType(Native, out var Value))
                return UnsupportedShape(Canonical(Native), "unsupported reference");
            if (Depth > 64)
                return UnsupportedShape(Canonical(Value), "structured CLI type is nested too deeply");
            Value = clang.getCanonicalType(Value.UnqualifiedType);
            string Name = StripValueQualifications(Canonical(Value));
            if (Name == "std::monostate")
            {
                return bInsideVariant
                    ? new FCliShape(FCliNodeKind.Null, Name)
                    : UnsupportedShape(Name, "std::monostate is only supported as a std::variant alternative");
            }
            if (Name == "AgentEngine::FByteBuffer")
                return new FCliShape(FCliNodeKind.ByteString, Name);
            if (Name == "std::string")
                return new FCliShape(FCliNodeKind.String, Name);

            var Container = System.Text.RegularExpressions.Regex.Match(Name,
                @"^std::(vector|deque|list|array|map|unordered_map|set|unordered_set|optional|variant)<");
            if (Container.Success)
            {
                string Kind = Container.Groups[1].Value;
                int Count = clang.Type_getNumTemplateArguments(Value);
                if (Kind == "vector" && Count > 0)
                {
                    string ElementName = StripValueQualifications(Canonical(clang.Type_getTemplateArgumentAsType(Value, 0)));
                    if (ElementName == "std::byte")
                        return new FCliShape(FCliNodeKind.ByteString, Name);
                }
                if (Kind is "optional" or "vector" or "deque" or "list" or "array" or "set" or "unordered_set")
                {
                    if (Count < 1)
                        return UnsupportedShape(Name, $"unsupported CLI type '{Name}'");
                    var Element = BuildCliShape(clang.Type_getTemplateArgumentAsType(Value, 0), Structs, Enums, false, Depth + 1);
                    FCliNodeKind NodeKind = Kind switch
                    {
                        "optional" => FCliNodeKind.Optional,
                        "array" => FCliNodeKind.Array,
                        "set" or "unordered_set" => FCliNodeKind.Set,
                        _ => FCliNodeKind.Sequence,
                    };
                    return new FCliShape(NodeKind, Name, Element: Element);
                }
                if (Kind is "map" or "unordered_map")
                {
                    if (Count < 2)
                        return UnsupportedShape(Name, $"unsupported CLI type '{Name}'");
                    var Key = BuildCliShape(clang.Type_getTemplateArgumentAsType(Value, 0), Structs, Enums, false, Depth + 1);
                    var Mapped = BuildCliShape(clang.Type_getTemplateArgumentAsType(Value, 1), Structs, Enums, false, Depth + 1);
                    return new FCliShape(FCliNodeKind.Map, Name, Key: Key, Value: Mapped);
                }
                if (Count < 1)
                    return UnsupportedShape(Name, $"unsupported CLI type '{Name}'");
                var Alternatives = new List<FCliShape>();
                for (uint Index = 0; Index < Count; ++Index)
                    Alternatives.Add(BuildCliShape(clang.Type_getTemplateArgumentAsType(Value, Index), Structs, Enums, true, Depth + 1));
                return new FCliShape(FCliNodeKind.Variant, Name, Alternatives: Alternatives.ToImmutableArray());
            }

            if (Value.kind == CXTypeKind.CXType_Enum)
            {
                string? Qualified = TryQualifiedName(clang.getTypeDeclaration(Value));
                return new FCliShape(FCliNodeKind.Enum, Qualified ?? Name, Qualified != null && Enums.Contains(Qualified));
            }
            if (Value.kind == CXTypeKind.CXType_Bool)
                return new FCliShape(FCliNodeKind.Boolean, Name);
            if (Value.kind is CXTypeKind.CXType_Char_S or CXTypeKind.CXType_Char_U or CXTypeKind.CXType_SChar or
                CXTypeKind.CXType_UChar or CXTypeKind.CXType_Short or CXTypeKind.CXType_UShort or
                CXTypeKind.CXType_Int or CXTypeKind.CXType_UInt or CXTypeKind.CXType_Long or
                CXTypeKind.CXType_ULong or CXTypeKind.CXType_LongLong or CXTypeKind.CXType_ULongLong or
                CXTypeKind.CXType_WChar)
                return new FCliShape(FCliNodeKind.Integer, Name);
            if (Value.kind is CXTypeKind.CXType_Float or CXTypeKind.CXType_Double)
                return new FCliShape(FCliNodeKind.Number, Name);
            if (Value.kind == CXTypeKind.CXType_LongDouble)
                return UnsupportedShape(Name, $"unsupported CLI type '{Name}'");
            if (Value.kind == CXTypeKind.CXType_Record)
            {
                string? Qualified = TryQualifiedName(clang.getTypeDeclaration(Value));
                if (Qualified != null && Structs.Contains(Qualified))
                    return new FCliShape(FCliNodeKind.Struct, Qualified, true);
                string Label = Qualified ?? Name;
                return new FCliShape(FCliNodeKind.Struct, Label, false, Detail: $"unreflected struct '{Label}'");
            }
            return UnsupportedShape(Name, $"unsupported CLI type '{Name}'");
        }
    }
}
