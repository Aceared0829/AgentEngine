using System.Collections.Immutable;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using ClangSharp.Interop;
using static ClangSharp.Interop.CXCursorKind;
using static ClangSharp.Interop.CXChildVisitResult;

namespace AgentEngine.ReflectionCodeGen
{
    internal static partial class CppHeaderScanner
    {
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

        private static unsafe FSTypeScriptModule? ScanTypeScript(
            List<CXCursor> Markers, Dictionary<uint, CXCursor> Declarations,
            Dictionary<uint, CXCursor> Variables, Dictionary<uint, CXCursor> FunctionTargets,
            Dictionary<uint, FAnnotationOptions> ParsedOptions, byte[] Source,
            Dictionary<uint, uint> Expansions, List<FReflectedType> ReflectedTypes, CXTranslationUnit Unit,
            DiagnosticBag Diagnostics, FExternalMetadata? External = null)
        {
            var Types = new List<FSTSType>();
            var Functions = new List<FSTSFunction>();
            var StaticValues = new List<FSTSStaticValue>();
            var TypeCursors = new Dictionary<string, CXCursor>(StringComparer.Ordinal);
            var Builders = new Dictionary<string, FSTSTypeBuilder>(StringComparer.Ordinal);
            var Delegates = new List<FDelegateModel>();

            foreach (var Marker in Markers)
            {
                try
                {
                string Annotation = GetSpelling(Marker.Spelling);
                uint Start = GetOffset(Marker.Extent.Start);
                ParsedOptions.TryGetValue(Start, out var Options);
                if (Options == null)
                    continue;
                if (Options.TSSubclassable && Annotation != "AGENT_CLASS")
                    return ErrorTypeScript<FSTypeScriptModule>(Diagnostics, HeaderPath(Marker), $"TSSubclassable is only valid on AGENT_CLASS");
                if (!Options.TSExport || Annotation is not ("AGENT_ENUM" or "AGENT_CLASS" or "AGENT_STRUCT" or "AGENT_INTERFACE"))
                    continue;
                uint Offset = GetDeclarationOffset(Marker, Source, Expansions, Declarations.Keys);
                if (!Declarations.TryGetValue(Offset, out var NativeType))
                    return ErrorTypeScript<FSTypeScriptModule>(Diagnostics, HeaderPath(Marker), $"missing type after {Annotation}");
                string NativeName = GetQualifiedName(NativeType, HeaderPath(Marker), Diagnostics) ?? "";
                if (NativeName.Length == 0)
                    return null;
                var Reflected = ReflectedTypes.FirstOrDefault(Type => Type.Name == NativeName);
                if (Reflected == null)
                    return ErrorTypeScript<FSTypeScriptModule>(Diagnostics, HeaderPath(Marker), $"missing reflected type {NativeName}");
                string Name = Options.TSName ?? NativeName.Split("::")[^1];
                string Path = CombinePath(NativeNamespacePath(NativeName), Name);
                string Description = DocCommentParser.Parse(Encoding.UTF8.GetString(Source, 0, (int)GetOffset(Marker.Location)));
                var PureVirtuals = new List<FSTSPureVirtual>();
                CollectPureVirtuals(NativeType, new HashSet<string>(StringComparer.Ordinal), PureVirtuals);
                string? BaseNativeName = Reflected.Bases.FirstOrDefault();
                var ExternalBase = BaseNativeName == null ? null : External?.FindType(BaseNativeName);
                Types.Add(new(NativeName, Name, Path, Reflected.Kind,
                    Options.TSSubclassable || Annotation == "AGENT_INTERFACE", Description,
                    HeaderPath(Marker), [], [], [], [], [.. Reflected.Values.Select(Value =>
                        new FEnumValue(Value.Name, Value.Value))])
                {
                    IsAggregate = IsAggregateType(NativeType),
                    HasDeletedDestructor = HasDeletedDestructor(NativeType),
                    HasPrivateDestructor = HasPrivateDestructor(NativeType),
                    IsFinal = HasFinalAttribute(NativeType),
                    IsAbstract = clang.CXXRecord_isAbstract(NativeType) != 0,
                    PureVirtuals = [.. PureVirtuals],
                    IsInterface = Annotation == "AGENT_INTERFACE",
                    HasVirtualDestructor = HasVirtualDestructor(NativeType),
                    BaseNativeName = BaseNativeName,
                    BaseTSType = ExternalBase == null ? null : ExternalBase.Module + "." + ExternalBase.TSPath,
                    BaseImportSpecifier = ExternalBase?.ImportSpecifier,
                    BaseExternalModule = ExternalBase?.Module
                });
                TypeCursors[NativeName] = NativeType;
                Builders[NativeName] = new FSTSTypeBuilder(Types[^1]);
                }
                catch (DiagnosticAbort)
                {
                    continue;
                }
            }

            // 委托别名在类型之后扫描，允许签名引用当前头已经入表的类/结构体/枚举。
            foreach (var Marker in Markers)
            {
                try
                {
                    string Annotation = GetSpelling(Marker.Spelling);
                    if (Annotation != "AGENT_DELEGATE")
                        continue;
                    uint Start = GetOffset(Marker.Extent.Start);
                    if (!ParsedOptions.TryGetValue(Start, out var Options) || !Options.TSExport)
                        continue;
                    string Origin = HeaderPath(Marker);
                    uint Offset = GetDeclarationOffset(Marker, Source, Expansions, Declarations.Keys);
                    if (!Declarations.TryGetValue(Offset, out var Alias) || Alias.Kind != CXCursor_TypeAliasDecl)
                    {
                        Diagnostics.Error(DiagnosticCodes.MissingDeclaration, SourceLocation.FromOrigin(Origin),
                            "expected a using alias after AGENT_DELEGATE");
                        continue;
                    }
                    string Description = DocCommentParser.Parse(
                        Encoding.UTF8.GetString(Source, 0, (int)GetOffset(Marker.Location)));
                    var Model = ReadDelegate(Alias, Options, Description, Origin, Types, Delegates, Diagnostics,
                        External, ReflectedTypes);
                    if (Model != null)
                        Delegates.Add(Model);
                }
                catch (DiagnosticAbort)
                {
                    continue;
                }
            }

            // 类型先全部入表，允许签名引用当前头后面的类型。
            var HandledMembers = new HashSet<uint>();
            foreach (var Type in Types)
            {
                var Cursor = TypeCursors[Type.NativeName];
                var Builder = Builders[Type.NativeName];
                var Members = new List<CXCursor>();
                Cursor.VisitChildren((Child, _, _) =>
                {
                    Members.Add(Child);
                    return CXChildVisit_Continue;
                }, default);
                uint Begin = GetOffset(Cursor.Extent.Start), End = GetOffset(Cursor.Extent.End);
                foreach (var Marker in Markers.Where(Item => GetOffset(Item.Location) > Begin && GetOffset(Item.Location) < End))
                {
                    try
                    {
                    string Annotation = GetSpelling(Marker.Spelling);
                    uint MarkerStart = GetOffset(Marker.Extent.Start);
                    if (!ParsedOptions.TryGetValue(MarkerStart, out var Options) || !Options.TSExport)
                        continue;
                    if (Annotation is "AGENT_ENUM" or "AGENT_CLASS" or "AGENT_STRUCT" or "AGENT_INTERFACE" or "AGENT_GENERATED_BODY")
                        continue;
                    if (Members.Any(Member => Member.Kind is CXCursor_ClassDecl or CXCursor_StructDecl or CXCursor_EnumDecl &&
                        MarkerStart >= GetOffset(Member.Extent.Start) && MarkerStart < GetOffset(Member.Extent.End)))
                        continue;
                    uint MemberOffset = GetDeclarationOffset(Marker, Source, Expansions, Members.Select(Member => GetOffset(Member.Extent.Start)));
                    var Target = Members.FirstOrDefault(Member => GetOffset(Member.Extent.Start) == MemberOffset);
                    string Origin = HeaderPath(Marker);
                    string Description = DocCommentParser.Parse(Encoding.UTF8.GetString(Source, 0, (int)GetOffset(Marker.Location)));
                    string NativeMember = GetSpelling(Target.Spelling);
                    if (NativeMember.Length == 0)
                        return ErrorTypeScript<FSTypeScriptModule>(Diagnostics, Origin, $"missing {Annotation} member");
                    HandledMembers.Add(MarkerStart);
                    string Name = Options.TSName ?? NativeMember;
                    string Path = CombinePath(Type.TSPath, Name);
                    string NativePath = Type.NativeName + "::" + NativeMember;
                    if (Annotation == "AGENT_PROPERTY" && Target.Kind is CXCursor_FieldDecl or CXCursor_VarDecl)
                    {
                        var PropertyType = ClassifyTSType(clang.getCursorType(Target), false, Origin, Types, Delegates, Diagnostics, false, External, false, ReflectedTypes);
                        if (PropertyType == null)
                            return null;
                        bool bConstant = Regex.IsMatch(Encoding.UTF8.GetString(Source,
                            (int)GetOffset(Target.Extent.Start), (int)(GetOffset(Target.Extent.End) - GetOffset(Target.Extent.Start))), @"\bconstexpr\b");
                        Builder.AddProperty(new(NativeMember, Name, Path, NativePath, PropertyType,
                            Options.TSReadOnly || Options.TSEvent, Target.Kind == CXCursor_VarDecl, Description, Origin, bConstant)
                        {
                            IsConst = clang.isConstQualifiedType(clang.getCursorType(Target)) != 0,
                            EventOnly = Options.TSEvent
                        });
                    }
                    else if (Annotation == "AGENT_FUNCTION" && Target.Kind == CXCursor_CXXMethod)
                    {
                        bool bStatic = clang.CXXMethod_isStatic(Target) != 0;
                        bool bVirtual = clang.CXXMethod_isVirtual(Target) != 0;
                        bool bPureVirtual = clang.CXXMethod_isPureVirtual(Target) != 0;
                        bool bOverride = Options.TSOverride || (Type.IsInterface && bPureVirtual);
                        bool bFinal = HasFinalAttribute(Target);
                        var Spec = ExceptionSpecification(Target);
                        ExceptionSpecKind SpecKind = Spec switch
                        {
                            CXCursor_ExceptionSpecificationKind.CXCursor_ExceptionSpecificationKind_BasicNoexcept => ExceptionSpecKind.Noexcept,
                            CXCursor_ExceptionSpecificationKind.CXCursor_ExceptionSpecificationKind_NoThrow => ExceptionSpecKind.NoThrow,
                            CXCursor_ExceptionSpecificationKind.CXCursor_ExceptionSpecificationKind_DynamicNone => ExceptionSpecKind.DynamicNone,
                            CXCursor_ExceptionSpecificationKind.CXCursor_ExceptionSpecificationKind_ComputedNoexcept => ExceptionSpecKind.Computed,
                            CXCursor_ExceptionSpecificationKind.CXCursor_ExceptionSpecificationKind_None => ExceptionSpecKind.None,
                            _ => ExceptionSpecKind.Other
                        };
                        string? Computed = Spec == CXCursor_ExceptionSpecificationKind.CXCursor_ExceptionSpecificationKind_ComputedNoexcept
                            ? ComputedNoexceptExpression(Target, Unit) : null;
                        var RefQualifier = clang.Type_getCXXRefQualifier(clang.getCursorType(Target));
                        var Parameters = ReadTSParameters(Target, Origin, Types, Delegates, Diagnostics, External, ReflectedTypes);
                        if (Parameters == null)
                            return null;
                        var ReturnType = ReadTSReturn(Target, Origin, Types, Delegates, Diagnostics, true, External, ReflectedTypes);
                        if (ReturnType == null)
                            return null;
                        int Defaults = CountDefaults(Target, Source);
                        var DefaultValues = Defaults == 0 ? [] : ReadTypeScriptDefaults(Target, Defaults, Source, Parameters);
                        bool bDefaultsLiteral = DefaultValues != null;
                        DefaultValues ??= [];
                        for (int Index = Parameters.Count - Defaults; Index < Parameters.Count; ++Index)
                            Parameters[Index] = Parameters[Index] with { Optional = true };
                        Builder.AddMethod(new(NativeMember, Name, Path, NativePath,
                            GetSpelling(clang.getCursorType(Target).Spelling), ReturnType, [.. Parameters],
                            Defaults, [.. DefaultValues], bStatic, bOverride, Description, Origin,
                            Const: clang.CXXMethod_isConst(Target) != 0,
                            PureVirtual: bPureVirtual && bOverride,
                            LValueQualified: RefQualifier == CXRefQualifierKind.CXRefQualifier_LValue)
                        {
                            IsVirtual = bVirtual,
                            IsPureVirtual = bPureVirtual,
                            IsFinal = bFinal,
                            IsVariadic = clang.Cursor_isVariadic(Target) != 0,
                            IsRValueQualified = RefQualifier == CXRefQualifierKind.CXRefQualifier_RValue,
                            IsVolatile = GetSpelling(clang.getCursorType(Target).Spelling).Contains("volatile", StringComparison.Ordinal),
                            Access = ToAccessKind(clang.getCXXAccessSpecifier(Target)),
                            ExceptionSpec = SpecKind,
                            ComputedNoexcept = Computed,
                            DefaultsAreLiteral = bDefaultsLiteral,
                            Async = Options.TSAsync,
                            ThreadSafe = Options.TSThreadSafe
                        });
                    }
                    else if (Annotation == "AGENT_CONSTRUCTOR" && Target.Kind == CXCursor_Constructor)
                    {
                        bool bAbstract = clang.CXXRecord_isAbstract(TypeCursors[Type.NativeName]) != 0;
                        var Access = clang.getCXXAccessSpecifier(Target);
                        bool bProtected = Access == CX_CXXAccessSpecifier.CX_CXXProtected ||
                            (Type.Subclassable && bAbstract) || Type.IsInterface;
                        var Parameters = ReadTSParameters(Target, Origin, Types, Delegates, Diagnostics, External, ReflectedTypes);
                        if (Parameters == null)
                            return null;
                        int Defaults = CountDefaults(Target, Source);
                        string[]? DefaultValues = Defaults == 0 ? [] : ReadTypeScriptDefaults(Target, Defaults, Source, Parameters);
                        bool bDefaultsLiteral = DefaultValues != null;
                        DefaultValues ??= [];
                        for (int Index = Parameters.Count - Defaults; Index < Parameters.Count; ++Index)
                            Parameters[Index] = Parameters[Index] with { Optional = true };
                        Builder.AddConstructor(new(GetSpelling(Target.DisplayName), [.. Parameters], Defaults, Origin, [.. DefaultValues], bProtected)
                        {
                            Access = ToAccessKind(Access),
                            IsDeleted = clang.CXXMethod_isDeleted(Target) != 0,
                            IsVariadic = clang.Cursor_isVariadic(Target) != 0,
                            DefaultsAreLiteral = bDefaultsLiteral
                        });
                    }
                    else
                    {
                        return ErrorTypeScript<FSTypeScriptModule>(Diagnostics, Origin, $"misplaced {Annotation}");
                    }
                    }
                    catch (DiagnosticAbort)
                    {
                        continue;
                    }
                }
            }

            // 命名空间/全局变量，以及不属于 TS 类型的成员都不允许静默遗漏。
            foreach (var Marker in Markers)
            {
                try
                {
                string Annotation = GetSpelling(Marker.Spelling);
                uint Start = GetOffset(Marker.Extent.Start);
                if (!ParsedOptions.TryGetValue(Start, out var Options) || !Options.TSExport)
                    continue;
                string Origin = HeaderPath(Marker);
                if (Annotation == "AGENT_FUNCTION")
                {
                    if (!FunctionTargets.TryGetValue(Start, out var Function))
                        return ErrorTypeScript<FSTypeScriptModule>(Diagnostics, Origin, $"missing function after AGENT_FUNCTION");
                    var Parent = clang.getCursorSemanticParent(Function);
                    if (Parent.Kind is CXCursor_ClassDecl or CXCursor_StructDecl)
                    {
                        string Owner = GetQualifiedName(Parent, Origin, Diagnostics) ?? "";
                        if (!Types.Any(Type => Type.NativeName == Owner))
                            return ErrorTypeScript<FSTypeScriptModule>(Diagnostics, Origin, $"TS member requires TSExport on {Owner}");
                        continue;
                    }
                    string NativeName = GetQualifiedName(Function, Origin, Diagnostics) ?? "";
                    if (NativeName.Length == 0)
                        return null;
                    string Name = Options.TSName ?? GetSpelling(Function.Spelling);
                    string Path = CombinePath(NamespacePath(Function), Name);
                    var Parameters = ReadTSParameters(Function, Origin, Types, Delegates, Diagnostics, External, ReflectedTypes);
                    if (Parameters == null)
                        return null;
                    var ReturnType = ReadTSReturn(Function, Origin, Types, Delegates, Diagnostics, true, External, ReflectedTypes);
                    if (ReturnType == null)
                        return null;
                    int Defaults = CountDefaults(Function, Source);
                    var DefaultValues = Defaults == 0 ? [] : ReadTypeScriptDefaults(Function, Defaults, Source, Parameters);
                    bool bDefaultsLiteral = DefaultValues != null;
                    DefaultValues ??= [];
                    for (int Index = Parameters.Count - Defaults; Index < Parameters.Count; ++Index)
                        Parameters[Index] = Parameters[Index] with { Optional = true };
                    Functions.Add(new(NativeName, Name, Path, GetSpelling(clang.getCursorType(Function).Spelling),
                        ReturnType, [.. Parameters], Defaults, [.. DefaultValues], false, null,
                        DocCommentParser.Parse(Encoding.UTF8.GetString(Source, 0, (int)GetOffset(Marker.Location))), Origin)
                    {
                        IsVariadic = clang.Cursor_isVariadic(Function) != 0,
                        Override = Options.TSOverride,
                        DefaultsAreLiteral = bDefaultsLiteral,
                        Async = Options.TSAsync,
                        ThreadSafe = Options.TSThreadSafe
                    });
                    continue;
                }
                if (Annotation != "AGENT_PROPERTY")
                    continue;
                if (HandledMembers.Contains(Start))
                    continue;
                uint Offset = GetDeclarationOffset(Marker, Source, Expansions, Variables.Keys);
                if (!Variables.TryGetValue(Offset, out var Variable))
                    return ErrorTypeScript<FSTypeScriptModule>(Diagnostics, Origin, $"expected a variable after AGENT_PROPERTY");
                var OwnerCursor = clang.getCursorSemanticParent(Variable);
                if (OwnerCursor.Kind is CXCursor_ClassDecl or CXCursor_StructDecl)
                {
                    string Owner = GetQualifiedName(OwnerCursor, Origin, Diagnostics) ?? "";
                    return ErrorTypeScript<FSTypeScriptModule>(Diagnostics, Origin, $"TS member requires TSExport on {Owner}");
                }
                string NativePath = GetQualifiedName(Variable, Origin, Diagnostics) ?? "";
                if (NativePath.Length == 0)
                    return null;
                var VariableType = ClassifyTSType(clang.getCursorType(Variable), false, Origin, Types, Delegates, Diagnostics, false, External, false, ReflectedTypes);
                if (VariableType == null)
                    return null;
                string NativeVariable = GetSpelling(Variable.Spelling);
                string VariableName = Options.TSName ?? NativeVariable;
                string VariablePath = CombinePath(NamespacePath(Variable), VariableName);
                string OwnerName = NativePath.EndsWith("::" + NativeVariable, StringComparison.Ordinal)
                    ? NativePath[..^(NativeVariable.Length + 2)] : "";
                bool bConstant = Regex.IsMatch(Encoding.UTF8.GetString(Source,
                    (int)GetOffset(Variable.Extent.Start), (int)(GetOffset(Variable.Extent.End) - GetOffset(Variable.Extent.Start))), @"\bconstexpr\b");
                StaticValues.Add(new(NativeVariable, VariableName, VariablePath, NativePath, OwnerName,
                    VariableType, Options.TSReadOnly || Options.TSEvent,
                    DocCommentParser.Parse(Encoding.UTF8.GetString(Source, 0, (int)GetOffset(Marker.Location))), Origin, bConstant)
                {
                    IsConst = clang.isConstQualifiedType(clang.getCursorType(Variable)) != 0,
                    EventOnly = Options.TSEvent
                });
                }
                catch (DiagnosticAbort)
                {
                    continue;
                }
            }

            // 接口没有显式构造时提供受保护默认构造，供 TS 派生类 super() 使用；直接 new 仍被拒绝。
            // 必须在 Build 之后检查，因为显式构造是在成员扫描阶段写入 builder 的。
            for (int TypeIndex = 0; TypeIndex < Types.Count; ++TypeIndex)
            {
                var Type = Builders[Types[TypeIndex].NativeName].Build();
                if (Type.IsInterface && Type.Constructors.Length == 0 &&
                    !HasDeclaredConstructor(TypeCursors[Type.NativeName]) &&
                    HasUsableDefaultConstructor(TypeCursors[Type.NativeName]))
                {
                    string Signature = Type.NativeName.Split("::")[^1] + "()";
                    Builders[Type.NativeName].AddConstructor(
                        new FSTSConstructor(Signature, [], 0, Type.Origin, [], true)
                        {
                            Access = AccessKind.Protected
                        });
                    Type = Builders[Type.NativeName].Build();
                }
                Types[TypeIndex] = Type;
            }

            // TypeScript 不允许同一构造器重载组混用 public/protected；存在 protected 时整组按 protected 开放给 super()。
            for (int TypeIndex = 0; TypeIndex < Types.Count; ++TypeIndex)
            {
                var Type = Types[TypeIndex];
                if (!Type.Subclassable ||
                    !Type.Constructors.Any(Constructor => Constructor.Protected) ||
                    !Type.Constructors.Any(Constructor => !Constructor.Protected))
                    continue;
                Types[TypeIndex] = Type with
                {
                    Constructors = Type.Constructors.Select(Constructor => Constructor with { Protected = true }).ToImmutableArray()
                };
            }

            // 静态成员也进入 Function/StaticValue，便于 NAPI 挂到类构造函数对象。
            for (int TypeIndex = 0; TypeIndex < Types.Count; ++TypeIndex)
            {
                var Type = Types[TypeIndex];
                var StaticMethods = Type.Methods.Where(Method => Method.Static).ToArray();
                foreach (var Method in StaticMethods)
                {
                    Functions.Add(new(Method.NativePath, Method.Name, Method.TSPath, Method.Signature,
                        Method.ReturnType, Method.Parameters, Method.Defaults, Method.DefaultValues, true, Type.NativeName,
                        Method.Description, Method.Origin, Type.TSPath)
                    {
                        Async = Method.Async,
                        ThreadSafe = Method.ThreadSafe
                    });
                }
                if (StaticMethods.Length > 0)
                    Types[TypeIndex] = Type with { Methods = Type.Methods.Where(Method => !Method.Static).ToImmutableArray() };
                StaticValues.AddRange(Type.AllStaticValues);
            }

            return new FSTypeScriptModule([.. Types], [.. Functions], [.. StaticValues]) { Delegates = [.. Delegates] };
        }

        private static AccessKind ToAccessKind(CX_CXXAccessSpecifier Access) => Access switch
        {
            CX_CXXAccessSpecifier.CX_CXXProtected => AccessKind.Protected,
            CX_CXXAccessSpecifier.CX_CXXPrivate => AccessKind.Private,
            _ => AccessKind.Public
        };

        private static unsafe string HeaderPath(CXCursor Cursor)
        {
            var Location = Cursor.Location;
            Location.GetFileLocation(out var File, out uint Line, out _, out _);
            return $"{GetSpelling(clang.getFileName(File))}:{Line}";
        }
    }
}
