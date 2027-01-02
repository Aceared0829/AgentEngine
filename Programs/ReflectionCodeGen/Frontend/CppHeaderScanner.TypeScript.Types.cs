using System.Text.RegularExpressions;
using ClangSharp.Interop;
using static ClangSharp.Interop.CXCursorKind;
using static ClangSharp.Interop.CXChildVisitResult;

namespace AgentEngine.ReflectionCodeGen
{
    internal static partial class CppHeaderScanner
    {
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

        private static bool IsCancellationTokenType(string? NativeName, string ValueType) =>
            NativeName == "AgentEngine::FCancellationToken" || ValueType == "AgentEngine::FCancellationToken";

        private static unsafe FSType? ClassifyTSType(CXType Native, bool bParameter, string Origin,
            List<FSTSType> Types, IReadOnlyList<FDelegateModel> Delegates, DiagnosticBag Diagnostics,
            bool bAllowUniquePtr = false, FExternalMetadata? External = null,
            bool bAllowMonostate = false, IReadOnlyList<FReflectedType>? Reflected = null,
            bool bAllowCancellation = false)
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
                if (IsCancellationTokenType(NativeName, ValueType))
                {
                    if (!bAllowCancellation || bPointer || (bReference && !bReadOnly))
                    {
                        return ErrorTypeScript<FSType>(Diagnostics, Origin,
                            bAllowCancellation
                                ? $"FCancellationToken parameter '{NativeType}' must be passed by value or const reference"
                                : $"FCancellationToken cannot be used in '{NativeType}'; only by-value or const-reference parameters are supported",
                            DiagnosticCodes.InvalidCancellationTokenUse);
                    }
                    return new FSType(FTSTypeKind.CancellationToken, NativeType, ValueType, "CancellationToken",
                        bReference, false, bReadOnly, 0, "AgentEngine::FCancellationToken");
                }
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


        private static string[]? ReadTypeScriptDefaults(CXCursor Target, int Count, byte[] Source,
            IReadOnlyList<FSTSParameter> Parameters)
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
                bool bLiteral = Equal >= 0 && System.Text.RegularExpressions.Regex.IsMatch(Value,
                    """^(?:true|false|nullptr|[+-]?[0-9]+(?:[.][0-9]+)?[fFlLuU]*|"[^"\\]*")$""");
                bool bCancellationDefault = Equal >= 0 && Value == "{}" &&
                    Index < Parameters.Count && Parameters[Index].Type.Kind == FTSTypeKind.CancellationToken;
                if (!bLiteral && !bCancellationDefault)
                    return null;
                Values.Add(Value);
            }
            return Values.ToArray();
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
                var Type = ClassifyTSType(clang.getCursorType(Argument), true, Origin, Types, Delegates, Diagnostics, false, External, false, Reflected, true);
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
            var Result = clang.getCanonicalType(clang.getCursorResultType(Function));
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
    }
}
