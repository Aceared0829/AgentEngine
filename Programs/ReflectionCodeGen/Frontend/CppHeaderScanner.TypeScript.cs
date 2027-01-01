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

        private static string? ParseDelegateFunctionType(string? Literal)
        {
            if (string.IsNullOrEmpty(Literal))
                return null;
            int Separator = Literal.IndexOf(" | ", StringComparison.Ordinal);
            if (Separator < 0)
                return null;
            string Function = Literal[(Separator + 3)..].Trim();
            if (Function.Length >= 2 && Function[0] == '(' && Function[^1] == ')' &&
                Function.Contains("=>", StringComparison.Ordinal))
                return Function[1..^1].Trim();
            return Function;
        }

        private static unsafe FSType? ClassifyTSType(CXType Native, bool bParameter, string Origin,
            List<FSTSType> Types, IReadOnlyList<FDelegateModel> Delegates, DiagnosticBag Diagnostics,
            bool bAllowUniquePtr = false, FExternalMetadata? External = null,
            bool bAllowMonostate = false, IReadOnlyList<FReflectedType>? Reflected = null)
        {
            var CanonicalType = clang.getCanonicalType(Native);
            if (Canonical(CanonicalType).Contains("volatile", StringComparison.Ordinal))
                return ErrorTypeScript<FSType>(Diagnostics, Origin, $"volatile-qualified types are not supported in TypeScript");
            if (CanonicalType.kind == CXTypeKind.CXType_RValueReference)
                return ErrorTypeScript<FSType>(Diagnostics, Origin, $"rvalue references are not supported in TypeScript");

            bool bReference = CanonicalType.kind == CXTypeKind.CXType_LValueReference;
            bool bPointer = CanonicalType.kind == CXTypeKind.CXType_Pointer;
            var ValueCursor = CanonicalType;
            if (bReference || bPointer)
                ValueCursor = clang.getCanonicalType(clang.getPointeeType(CanonicalType));
            bool bReadOnly = clang.isConstQualifiedType(ValueCursor) != 0;
            string ValueType = StripValueQualifications(Canonical(ValueCursor));
            string NativeType = Canonical(CanonicalType);
            string SourceSpelling = StripValueQualifications(GetSpelling(Native.Spelling));

            bool bDelegateCanonical = ValueType.StartsWith("AgentEngine::TDelegate<", StringComparison.Ordinal) ||
                ValueType.StartsWith("AgentEngine::TMulticastDelegate<", StringComparison.Ordinal);
            FDelegateModel? DelegateModel = null;
            CXCursor AliasDeclaration = default;
            bool bHasAliasDeclaration = false;
            string? AliasQualified = null;
            if (bDelegateCanonical)
            {
                var Unwrapped = Native;
                if (Unwrapped.kind is CXTypeKind.CXType_LValueReference or CXTypeKind.CXType_Pointer)
                    Unwrapped = clang.getPointeeType(Unwrapped);
                if (Unwrapped.kind == CXTypeKind.CXType_Elaborated)
                    Unwrapped = clang.Type_getNamedType(Unwrapped);
                AliasDeclaration = clang.getTypeDeclaration(Unwrapped);
                if (AliasDeclaration.Kind is CXCursor_TypeAliasDecl or CXCursor_TypedefDecl)
                {
                    bHasAliasDeclaration = true;
                    AliasQualified = GetQualifiedName(AliasDeclaration, Origin, Diagnostics) ?? "";
                    if (AliasQualified.Length == 0)
                        return null;
                }
                var Matches = new List<FDelegateModel>();
                if (AliasQualified is { Length: > 0 })
                    Matches.AddRange(Delegates.Where(Item => Item.AliasType == AliasQualified));
                if (Matches.Count == 0 && SourceSpelling.Length > 0)
                {
                    Matches.AddRange(Delegates.Where(Item => Item.AliasType == SourceSpelling));
                    if (Matches.Count == 0 && !SourceSpelling.Contains("::", StringComparison.Ordinal))
                        Matches.AddRange(Delegates.Where(Item =>
                            Item.AliasType.EndsWith("::" + SourceSpelling, StringComparison.Ordinal)));
                }
                if (Matches.Count > 1)
                    return ErrorTypeScript<FSType>(Diagnostics, Origin,
                        $"ambiguous delegate type '{NativeType}'; use the AGENT_DELEGATE alias name");
                DelegateModel = Matches.FirstOrDefault();
                if (DelegateModel == null)
                {
                    var ByCanonical = Delegates.Where(Item =>
                        Item.NativeType == ValueType || Item.NativeType == NativeType).ToArray();
                    if (ByCanonical.Length > 1)
                        return ErrorTypeScript<FSType>(Diagnostics, Origin,
                            $"ambiguous delegate type '{NativeType}'; use the AGENT_DELEGATE alias name");
                    DelegateModel = ByCanonical.FirstOrDefault();
                }
            }
            if (DelegateModel != null)
            {
                if (bPointer)
                    return ErrorTypeScript<FSType>(Diagnostics, Origin,
                        $"pointer to delegate '{NativeType}' is not supported in TypeScript");
                if (bParameter && bReference && !bReadOnly)
                    return ErrorTypeScript<FSType>(Diagnostics, Origin,
                        $"writable delegate reference '{NativeType}' is not supported; pass by value or const reference");
                return new FSType(FTSTypeKind.Delegate, DelegateModel.AliasType, DelegateModel.AliasType,
                    DelegateModel.TSPath, bReference, false, bReadOnly, 0, DelegateModel.NativeName)
                {
                    FunctionLiteral = bParameter,
                    Multicast = DelegateModel.Multicast,
                };
            }
            if (bDelegateCanonical)
            {
                // 只有规范类型确认是 TDelegate/TMulticastDelegate 后才匹配外部委托，
                // 避免同名 struct 或本地委托被上游元数据劫持。
                var ExternalDelegate = External?.FindDelegate(AliasQualified, SourceSpelling, NativeType, ValueType);
                if (ExternalDelegate != null)
                {
                    if (bPointer)
                        return ErrorTypeScript<FSType>(Diagnostics, Origin,
                            $"pointer to delegate '{NativeType}' is not supported in TypeScript");
                    if (bParameter && bReference && !bReadOnly)
                        return ErrorTypeScript<FSType>(Diagnostics, Origin,
                            $"writable delegate reference '{NativeType}' is not supported; pass by value or const reference");
                    string DelegateTS = bParameter && !string.IsNullOrEmpty(ExternalDelegate.FunctionLiteralTsType)
                        ? ExternalDelegate.FunctionLiteralTsType
                        : ExternalDelegate.Module + "." + ExternalDelegate.TSPath;
                    var Imports = External!.ImportsForExpression(
                        ExternalDelegate.FunctionLiteralTsType ?? DelegateTS, ExternalDelegate.Module,
                        ExternalDelegate.ImportSpecifier);
                    return new FSType(FTSTypeKind.Delegate, ExternalDelegate.NativeType, ExternalDelegate.NativeType,
                        DelegateTS, bReference, false, bReadOnly, 0, ExternalDelegate.NativeName)
                    {
                        FunctionLiteral = bParameter,
                        External = true,
                        ImportSpecifier = ExternalDelegate.ImportSpecifier,
                        ExternalModule = ExternalDelegate.Module,
                        ExternalImports = Imports,
                        Multicast = ExternalDelegate.Multicast,
                        DelegateFunctionType = ParseDelegateFunctionType(ExternalDelegate.FunctionLiteralTsType),
                    };
                }
                if (bHasAliasDeclaration && AliasQualified is { Length: > 0 })
                {
                    // 委托别名可能定义在另一份已登记的入口头中；这里保留限定别名，合并后再由 TypeScriptValidator 校验。
                    if (bPointer)
                        return ErrorTypeScript<FSType>(Diagnostics, Origin,
                            $"pointer to delegate '{NativeType}' is not supported in TypeScript");
                    if (bParameter && bReference && !bReadOnly)
                        return ErrorTypeScript<FSType>(Diagnostics, Origin,
                            $"writable delegate reference '{NativeType}' is not supported; pass by value or const reference");
                    return new FSType(FTSTypeKind.Delegate, AliasQualified, AliasQualified,
                        AliasQualified.Split("::")[^1], bReference, false, bReadOnly, 0, AliasQualified)
                    {
                        FunctionLiteral = bParameter
                    };
                }
                return ErrorTypeScript<FSType>(Diagnostics, Origin,
                    $"delegate type '{NativeType}' must be declared with AGENT_DELEGATE");
            }

            if (ValueType == "std::monostate")
            {
                if (!bAllowMonostate)
                    return ErrorTypeScript<FSType>(Diagnostics, Origin,
                        $"std::monostate is only supported as a std::variant alternative");
                if (bPointer)
                    return ErrorTypeScript<FSType>(Diagnostics, Origin,
                        $"pointer to non-class type '{NativeType}' is not supported in TypeScript");
                return new FSType(FTSTypeKind.Monostate, NativeType, ValueType, "undefined",
                    bReference, false, bReadOnly, 0);
            }
            if (ValueType == "AgentEngine::FByteBuffer" || ValueType == "std::vector<std::byte>")
            {
                if (bPointer)
                    return ErrorTypeScript<FSType>(Diagnostics, Origin,
                        $"pointer to byte buffer type '{NativeType}' is not supported in TypeScript");
                if (bParameter && bReference && !bReadOnly)
                    return ErrorTypeScript<FSType>(Diagnostics, Origin,
                        $"writable byte buffer reference '{NativeType}' is not supported; pass by value or const reference");
                return new FSType(FTSTypeKind.ByteBuffer, NativeType, ValueType, "Uint8Array",
                    bReference, false, bReadOnly, 0);
            }
            if (ValueType.StartsWith("std::span<const std::byte", StringComparison.Ordinal))
            {
                if (HasTopLevelComma(ValueType))
                    return ErrorTypeScript<FSType>(Diagnostics, Origin,
                        $"fixed-extent std::span<const std::byte, N> is not supported; use std::span<const std::byte>");
                if (!bParameter)
                    return ErrorTypeScript<FSType>(Diagnostics, Origin,
                        $"std::span<const std::byte> is only supported as an input parameter");
                if (bReference || bPointer)
                    return ErrorTypeScript<FSType>(Diagnostics, Origin,
                        $"std::span<const std::byte> must be passed by value");
                return new FSType(FTSTypeKind.ByteBuffer, NativeType, ValueType, "Uint8Array",
                    false, false, bReadOnly, 0, ByteView: true);
            }
            if (ValueType.StartsWith("std::variant<", StringComparison.Ordinal))
            {
                if (bPointer)
                    return ErrorTypeScript<FSType>(Diagnostics, Origin,
                        $"pointer to variant type '{NativeType}' is not supported in TypeScript");
                if (bParameter && bReference && !bReadOnly)
                    return ErrorTypeScript<FSType>(Diagnostics, Origin,
                        $"writable variant reference '{NativeType}' is not supported; pass by value or const reference");
                int Count = clang.Type_getNumTemplateArguments(ValueCursor);
                if (Count <= 0)
                    return ErrorTypeScript<FSType>(Diagnostics, Origin,
                        $"std::variant '{NativeType}' has no template arguments");
                var Alternatives = new List<FSType>();
                for (int Index = 0; Index < Count; ++Index)
                {
                    var Alternative = ClassifyTSType(clang.Type_getTemplateArgumentAsType(ValueCursor, (uint)Index),
                        false, Origin, Types, Delegates, Diagnostics, false, External, true, Reflected);
                    if (Alternative == null)
                        return null;
                    Alternatives.Add(Alternative);
                }
                string Union = string.Join(" | ", Alternatives.Select(Alternative => Alternative.TSType));
                return new FSType(FTSTypeKind.Variant, NativeType, ValueType, Union,
                    bReference, false, bReadOnly, 0, Alternatives: [.. Alternatives]);
            }

            if (ValueType.StartsWith("std::unique_ptr<", StringComparison.Ordinal))
            {
                if (!bAllowUniquePtr)
                {
                    return bParameter
                        ? ErrorTypeScript<FSType>(Diagnostics, Origin, $"std::unique_ptr parameters are not supported in TypeScript stage 2")
                        : ErrorTypeScript<FSType>(Diagnostics, Origin, $"std::unique_ptr is not supported here in TypeScript stage 2; only a free function or static member return type can transfer ownership");
                }
                if (bReference || bPointer)
                    return ErrorTypeScript<FSType>(Diagnostics, Origin, $"std::unique_ptr return value must be by value");
                if (bReadOnly)
                    return ErrorTypeScript<FSType>(Diagnostics, Origin, $"const std::unique_ptr return value is not supported in TypeScript stage 2");
                if (HasTopLevelComma(ValueType))
                    return ErrorTypeScript<FSType>(Diagnostics, Origin, $"std::unique_ptr with a custom deleter is not supported in TypeScript stage 2");
                var Pointee = clang.getCanonicalType(clang.Type_getTemplateArgumentAsType(ValueCursor, 0));
                if (Pointee.kind != CXTypeKind.CXType_Record ||
                    clang.getTypeDeclaration(Pointee).Kind != CXCursor_ClassDecl)
                    return ErrorTypeScript<FSType>(Diagnostics, Origin, $"std::unique_ptr requires a class pointee in TypeScript stage 2");
                if (clang.isConstQualifiedType(Pointee) != 0)
                    return ErrorTypeScript<FSType>(Diagnostics, Origin, $"std::unique_ptr<const T> is not supported in TypeScript stage 2");
                string PointeeName = GetQualifiedName(clang.getTypeDeclaration(Pointee), Origin, Diagnostics) ?? "";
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
                    return ErrorTypeScript<FSType>(Diagnostics, Origin, $"pointer to non-class type '{NativeType}' is not supported in TypeScript stage 2");
                if (bParameter && bReference && !bReadOnly)
                    return ErrorTypeScript<FSType>(Diagnostics, Origin, $"writable container/optional reference '{NativeType}' is not supported in TypeScript stage 2; pass by value or const reference");
                string ContainerKind = ContainerMatch.Success ? ContainerMatch.Groups[1].Value : "";
                if (ContainerKind.Length == 0)
                {
                    var Element = ClassifyTSType(clang.Type_getTemplateArgumentAsType(ValueCursor, 0), false, Origin, Types, Delegates, Diagnostics, false, External, false, Reflected);
                    if (Element == null)
                        return null;
                    return new FSType(FTSTypeKind.Optional, NativeType, ValueType, Element.TSType + " | undefined",
                        bReference, false, bReadOnly, 0, Element: Element);
                }
                if (ContainerKind is "map" or "unordered_map")
                {
                    var Key = ClassifyTSType(clang.Type_getTemplateArgumentAsType(ValueCursor, 0), false, Origin, Types, Delegates, Diagnostics, false, External, false, Reflected);
                    if (Key == null)
                        return null;
                    var Value = ClassifyTSType(clang.Type_getTemplateArgumentAsType(ValueCursor, 1), false, Origin, Types, Delegates, Diagnostics, false, External, false, Reflected);
                    if (Value == null)
                        return null;
                    return new FSType(FTSTypeKind.Map, NativeType, ValueType,
                        $"Map<{Key.TSType}, {Value.TSType}>", bReference, false, bReadOnly, 0, Key: Key, Value: Value);
                }
                var ElementType = ClassifyTSType(clang.Type_getTemplateArgumentAsType(ValueCursor, 0), false, Origin, Types, Delegates, Diagnostics, false, External, false, Reflected);
                if (ElementType == null)
                    return null;
                if (ContainerKind == "array")
                {
                    int Size = ArraySize(ValueType);
                    if (Size < 0)
                        return ErrorTypeScript<FSType>(Diagnostics, Origin, $"cannot determine std::array size for '{NativeType}'");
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
            FExternalTypeInfo? ExternalType = null;
            if (ValueCursor.kind == CXTypeKind.CXType_Void)
            {
                if (bParameter || bReference || bPointer)
                    return ErrorTypeScript<FSType>(Diagnostics, Origin, $"void is only supported as a return type");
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
                NativeName = GetQualifiedName(Declaration, Origin, Diagnostics);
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
                    return ErrorTypeScript<FSType>(Diagnostics, Origin, $"enum {NativeName} has no visible values");
                EnumValues = Values.ToArray();
                ExternalType = External?.FindType(NativeName);
                var Export = Types.FirstOrDefault(Type => Type.NativeName == NativeName && Type.Kind == "Enum");
                TSType = ExternalType != null
                    ? ExternalType.Module + "." + ExternalType.TSPath
                    : Export?.Name ?? NativeName.Split("::")[^1];
            }
            else if (ValueCursor.kind == CXTypeKind.CXType_Record)
            {
                var Declaration = clang.getTypeDeclaration(ValueCursor);
                NativeName = GetQualifiedName(Declaration, Origin, Diagnostics);
                if (NativeName == null)
                    return null;
                bool bClass = Declaration.Kind == CXCursor_ClassDecl ||
                    (Declaration.Kind == CXCursor_StructDecl &&
                     Reflected?.Any(Type => Type.Name == NativeName && Type.IsInterface) == true);
                Kind = bClass ? FTSTypeKind.Class : FTSTypeKind.Struct;
                ExternalType = External?.FindType(NativeName);
                var Export = Types.FirstOrDefault(Type => Type.NativeName == NativeName && Type.Kind == (bClass ? "Class" : "Struct"));
                if (ExternalType != null)
                {
                    string ExternalPath = bClass && bReadOnly && ExternalType.ReadOnlyTSPath != null
                        ? ExternalType.ReadOnlyTSPath
                        : ExternalType.TSPath;
                    TSType = ExternalType.Module + "." + ExternalPath;
                }
                else
                    TSType = Export?.Name ?? NativeName.Split("::")[^1];
                if (bClass && !bPointer && !bReference)
                    return ErrorTypeScript<FSType>(Diagnostics, Origin, $"class {NativeName} by value is not supported; use a pointer or reference");
                if (!bClass && bPointer)
                    return ErrorTypeScript<FSType>(Diagnostics, Origin, $"struct {NativeName} pointers are not supported in TypeScript stage 2");
                if (bPointer)
                    TSType += " | null";
            }
            else
            {
                return ErrorTypeScript<FSType>(Diagnostics, Origin, $"unsupported TypeScript type '{NativeType}'");
            }

            if (bPointer && Kind != FTSTypeKind.Class)
                return ErrorTypeScript<FSType>(Diagnostics, Origin, $"pointer to non-class type '{NativeType}' is not supported in TypeScript stage 2");
            if (bParameter && bReference && !bReadOnly && Kind != FTSTypeKind.Class)
                return ErrorTypeScript<FSType>(Diagnostics, Origin, $"writable non-class reference '{NativeType}' is not supported in TypeScript stage 2");
            return new(Kind, NativeType, ValueType, TSType, bReference, bPointer, bReadOnly, Bits, NativeName, EnumValues,
                External: ExternalType != null, ImportSpecifier: ExternalType?.ImportSpecifier,
                ExternalModule: ExternalType?.Module,
                ExternalImports: ExternalType != null && External != null
                    ? External.ImportsForExpression(TSType, ExternalType.Module, ExternalType.ImportSpecifier)
                    : null);
        }

        private static List<FSTSParameter>? ReadTSParameters(CXCursor Function, string Origin, List<FSTSType> Types,
            IReadOnlyList<FDelegateModel> Delegates, DiagnosticBag Diagnostics, FExternalMetadata? External = null,
            IReadOnlyList<FReflectedType>? Reflected = null)
        {
            var Parameters = new List<FSTSParameter>();
            for (uint Index = 0; Index < clang.Cursor_getNumArguments(Function); ++Index)
            {
                var Argument = clang.Cursor_getArgument(Function, Index);
                string Name = GetSpelling(Argument.Spelling);
                if (Name.Length == 0)
                    Name = "arg" + Index;
                if (!MacroAttributeParser.IsTSIdentifier(Name))
                    return ErrorTypeScript<List<FSTSParameter>>(Diagnostics, Origin, $"invalid TypeScript parameter name '{Name}'");
                var Type = ClassifyTSType(clang.getCursorType(Argument), true, Origin, Types, Delegates, Diagnostics, false, External, false, Reflected);
                if (Type == null)
                    return null;
                Parameters.Add(new(Name, Type, false));
            }
            return Parameters;
        }

        private static FSType? ReadTSReturn(CXCursor Function, string Origin, List<FSTSType> Types,
            IReadOnlyList<FDelegateModel> Delegates, DiagnosticBag Diagnostics, bool bAllowUniquePtr = true,
            FExternalMetadata? External = null, IReadOnlyList<FReflectedType>? Reflected = null)
        {
            var Result = clang.getCursorResultType(Function);
            string ResultName = Canonical(Result);
            var Expected = Regex.Match(ResultName, @"^std::expected<(.*), std::string>$");
            if (ResultName.StartsWith("std::expected<", StringComparison.Ordinal))
            {
                if (!Expected.Success)
                    return ErrorTypeScript<FSType>(Diagnostics, Origin, $"only std::expected<T, std::string> is supported");
                Result = clang.Type_getTemplateArgumentAsType(Result, 0);
            }
            var Type = ClassifyTSType(Result, false, Origin, Types, Delegates, Diagnostics, bAllowUniquePtr, External, false, Reflected);
            return Expected.Success && Type != null ? Type with { Expected = true } : Type;
        }

        private static unsafe bool HasDeletedDestructor(CXCursor Type) =>
            HasDeletedDestructor(Type, new HashSet<CXCursor>());

        private static unsafe bool HasDeletedDestructor(CXCursor Type, HashSet<CXCursor> Visited)
        {
            if (!Visited.Add(Type))
                return false;
            bool bDeleted = false;
            Type.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind == CXCursor_Destructor && clang.CXXMethod_isDeleted(Child) != 0)
                    bDeleted = true;
                else if (Child.Kind == CXCursor_CXXBaseSpecifier)
                {
                    var Base = clang.getTypeDeclaration(clang.getCursorType(Child));
                    if (Base.Kind is CXCursor_ClassDecl or CXCursor_StructDecl &&
                        HasDeletedDestructor(Base, Visited))
                        bDeleted = true;
                }
                return CXChildVisit_Continue;
            }, default);
            return bDeleted;
        }

        private static unsafe bool HasVirtualDestructor(CXCursor Type) =>
            HasVirtualDestructor(Type, new HashSet<CXCursor>());

        private static unsafe bool HasVirtualDestructor(CXCursor Type, HashSet<CXCursor> Visited)
        {
            if (!Visited.Add(Type))
                return false;
            bool bVirtual = false;
            Type.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind == CXCursor_Destructor && clang.CXXMethod_isVirtual(Child) != 0)
                    bVirtual = true;
                else if (Child.Kind == CXCursor_CXXBaseSpecifier)
                {
                    var Base = clang.getTypeDeclaration(clang.getCursorType(Child));
                    if (Base.Kind is CXCursor_ClassDecl or CXCursor_StructDecl &&
                        HasVirtualDestructor(Base, Visited))
                        bVirtual = true;
                }
                return CXChildVisit_Continue;
            }, default);
            return bVirtual;
        }

        private static unsafe bool HasDeclaredConstructor(CXCursor Type)
        {
            bool bDeclared = false;
            Type.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind == CXCursor_Constructor)
                    bDeclared = true;
                return CXChildVisit_Continue;
            }, default);
            return bDeclared;
        }

        private static unsafe bool HasUsableDefaultConstructor(CXCursor Type) =>
            HasUsableDefaultConstructor(Type, new HashSet<CXCursor>());

        private static unsafe bool HasUsableDefaultConstructor(CXCursor Type, HashSet<CXCursor> Visited)
        {
            if (!Visited.Add(Type))
                return true;
            var Constructors = new List<CXCursor>();
            var Bases = new List<CXCursor>();
            Type.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind == CXCursor_Constructor)
                    Constructors.Add(Child);
                else if (Child.Kind == CXCursor_CXXBaseSpecifier)
                    Bases.Add(clang.getTypeDeclaration(clang.getCursorType(Child)));
                return CXChildVisit_Continue;
            }, default);
            if (Constructors.Count > 0)
            {
                foreach (var Constructor in Constructors)
                {
                    if (clang.Cursor_getNumArguments(Constructor) != 0 ||
                        clang.CXXMethod_isDeleted(Constructor) != 0)
                        continue;
                    var Access = clang.getCXXAccessSpecifier(Constructor);
                    if (Access != CX_CXXAccessSpecifier.CX_CXXPrivate)
                        return true;
                }
                return false;
            }
            foreach (var Base in Bases)
            {
                if (Base.Kind is CXCursor_ClassDecl or CXCursor_StructDecl &&
                    !HasUsableDefaultConstructor(Base, Visited))
                    return false;
            }
            return true;
        }

        private static unsafe bool HasPrivateDestructor(CXCursor Type) =>
            HasPrivateDestructor(Type, new HashSet<CXCursor>());

        private static unsafe bool HasPrivateDestructor(CXCursor Type, HashSet<CXCursor> Visited)
        {
            if (!Visited.Add(Type))
                return false;
            bool bPrivate = false;
            Type.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind == CXCursor_Destructor &&
                    clang.getCXXAccessSpecifier(Child) == CX_CXXAccessSpecifier.CX_CXXPrivate)
                    bPrivate = true;
                else if (Child.Kind == CXCursor_CXXBaseSpecifier)
                {
                    var Base = clang.getTypeDeclaration(clang.getCursorType(Child));
                    if (Base.Kind is CXCursor_ClassDecl or CXCursor_StructDecl &&
                        HasPrivateDestructor(Base, Visited))
                        bPrivate = true;
                }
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

        // 用于跨继承层匹配同名同签名的虚覆盖：参数按规范化类型比较，返回类型不参与。
        private static unsafe string MethodKey(CXCursor Method)
        {
            var Parts = new List<string> { GetSpelling(Method.Spelling) };
            for (uint Index = 0; Index < clang.Cursor_getNumArguments(Method); ++Index)
            {
                var Argument = clang.Cursor_getArgument(Method, Index);
                Parts.Add(FSTSSignatureKey.NormalizeSignatureType(Canonical(clang.getCursorType(Argument))));
            }
            Parts.Add(clang.CXXMethod_isConst(Method) != 0 ? "const" : "");
            var Ref = clang.Type_getCXXRefQualifier(clang.getCursorType(Method));
            Parts.Add(Ref == CXRefQualifierKind.CXRefQualifier_LValue ? "&" :
                Ref == CXRefQualifierKind.CXRefQualifier_RValue ? "&&" : "");
            return string.Join("|", Parts);
        }

        // 收集类自身与继承链中仍未覆盖的纯虚方法，返回需要由 TSOverride 显式覆盖的签名。
        private static unsafe void CollectPureVirtuals(CXCursor Type, HashSet<string> Overrides,
            List<FSTSPureVirtual> Pending)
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
                    Pending.Add(new FSTSPureVirtual(Key, GetSpelling(Method.Spelling)));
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

        private static unsafe FDelegateModel? ReadDelegate(CXCursor Alias, FAnnotationOptions Options,
            string Description, string Origin, List<FSTSType> Types, List<FDelegateModel> Delegates,
            DiagnosticBag Diagnostics, FExternalMetadata? External = null,
            IReadOnlyList<FReflectedType>? Reflected = null)
        {
            string AliasName = GetQualifiedName(Alias, Origin, Diagnostics) ?? "";
            if (AliasName.Length == 0)
                return null;
            var CanonicalType = clang.getCanonicalType(clang.getCursorType(Alias));
            string NativeType = Canonical(CanonicalType);
            bool bMulticast = NativeType.Contains("TMulticastDelegate<", StringComparison.Ordinal);
            bool bSingle = NativeType.Contains("TDelegate<", StringComparison.Ordinal);
            if (!bMulticast && !bSingle)
                return ErrorTypeScript<FDelegateModel>(Diagnostics, Origin,
                    $"AGENT_DELEGATE requires TDelegate or TMulticastDelegate, found {NativeType}");
            if (clang.Type_getNumTemplateArguments(CanonicalType) < 1)
                return ErrorTypeScript<FDelegateModel>(Diagnostics, Origin,
                    $"AGENT_DELEGATE alias '{AliasName}' has no function signature");
            var FunctionType = clang.getCanonicalType(clang.Type_getTemplateArgumentAsType(CanonicalType, 0));
            if (FunctionType.kind is not (CXTypeKind.CXType_FunctionProto or CXTypeKind.CXType_FunctionNoProto))
                return ErrorTypeScript<FDelegateModel>(Diagnostics, Origin,
                    $"AGENT_DELEGATE alias '{AliasName}' must use a function type");
            var ReturnType = ClassifyTSType(clang.getResultType(FunctionType), false, Origin, Types, Delegates, Diagnostics, false, External, false, Reflected);
            if (ReturnType == null)
                return null;
            if (ReturnType.Kind == FTSTypeKind.Delegate)
                return ErrorTypeScript<FDelegateModel>(Diagnostics, Origin,
                    $"delegate return type is not supported for '{AliasName}'");
            if (ReturnType.IsReference)
                return ErrorTypeScript<FDelegateModel>(Diagnostics, Origin,
                    $"delegate return references are not supported for '{AliasName}'");
            if (bMulticast && ReturnType.Kind != FTSTypeKind.Void)
                return ErrorTypeScript<FDelegateModel>(Diagnostics, Origin,
                    $"TMulticastDelegate '{AliasName}' must return void");
            if (Options.TSEvent && !bMulticast)
                return ErrorTypeScript<FDelegateModel>(Diagnostics, Origin,
                    $"TSEvent requires TMulticastDelegate on '{AliasName}'");
            var Parameters = new List<FSTSParameter>();
            int Count = clang.getNumArgTypes(FunctionType);
            for (int Index = 0; Index < Count; ++Index)
            {
                var ParameterType = ClassifyTSType(clang.getArgType(FunctionType, (uint)Index), true, Origin, Types,
                    Delegates, Diagnostics, false, External, false, Reflected);
                if (ParameterType == null)
                    return null;
                if (ParameterType.Kind == FTSTypeKind.Delegate)
                    return ErrorTypeScript<FDelegateModel>(Diagnostics, Origin,
                        $"nested delegate parameter is not supported for '{AliasName}'");
                Parameters.Add(new("arg" + Index, ParameterType, false));
            }
            string Name = Options.TSName ?? AliasName.Split("::")[^1];
            string Path = CombinePath(NativeNamespacePath(AliasName), Name);
            return new FDelegateModel(AliasName, Name, Path, NativeType, AliasName, bMulticast, Options.TSEvent,
                ReturnType, [.. Parameters], Description, Origin)
            {
                ThreadSafe = Options.TSThreadSafe
            };
        }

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
                        var DefaultValues = Defaults == 0 ? [] : LiteralDefaults(Target, Defaults, Source);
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
                        string[]? DefaultValues = Defaults == 0 ? [] : LiteralDefaults(Target, Defaults, Source);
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
                    var DefaultValues = Defaults == 0 ? [] : LiteralDefaults(Function, Defaults, Source);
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
