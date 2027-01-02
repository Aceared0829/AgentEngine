using System.Collections.Immutable;
using System.Text;
using System.Text.RegularExpressions;

namespace AgentEngine.ReflectionCodeGen
{
    internal sealed record TsDeclarationOutput(string Declaration, string[] TopLevel);

    /// <summary>生成 .d.ts/.d.mts 声明文本和 ESM 入口需要的顶层导出名；只读模型。</summary>
    internal static class TsDeclarationEmitter
    {
        private static string Literal(string Value) => CppFormat.Literal(Value);

        private sealed class DeclarationNode
        {
            internal readonly Dictionary<string, DeclarationNode> Children = new(StringComparer.Ordinal);
            internal readonly List<string> Declarations = [];
        }

        private static string Documentation(string Text) => Text.Length == 0 ? "" :
            string.Join("\n", Text.Replace("*/", "* /", StringComparison.Ordinal)
                .Split('\n').Select(Line => "/// " + Line)) + "\n";

        private static string IndentDocumentation(string Text, int Spaces)
        {
            if (Text.Length == 0)
                return "";
            string Pad = new(' ', Spaces);
            return string.Join("\n", Text.TrimEnd('\n').Split('\n').Select(Line => Pad + Line)) + "\n";
        }

        private static bool UsesCancellation(FSType Type)
        {
            if (Type.Kind == FTSTypeKind.CancellationToken)
                return true;
            return (Type.Element != null && UsesCancellation(Type.Element)) ||
                   (Type.Key != null && UsesCancellation(Type.Key)) ||
                   (Type.Value != null && UsesCancellation(Type.Value)) ||
                   (Type.Alternatives != null && Type.Alternatives.Any(UsesCancellation));
        }

        private static bool UsesCancellation(FSTypeScriptModule Data, IReadOnlyList<FSTSFunction> Functions)
        {
            foreach (var Function in Functions)
            {
                if (UsesCancellation(Function.ReturnType) || Function.Parameters.Any(Parameter => UsesCancellation(Parameter.Type)))
                    return true;
            }
            foreach (var Type in Data.Types)
            {
                if (Type.Properties.Any(Property => UsesCancellation(Property.Type)))
                    return true;
                if (Type.Methods.Any(Method => UsesCancellation(Method.ReturnType) ||
                        Method.Parameters.Any(Parameter => UsesCancellation(Parameter.Type))))
                    return true;
                if (Type.Constructors.Any(Constructor =>
                        Constructor.Parameters.Any(Parameter => UsesCancellation(Parameter.Type))))
                    return true;
            }
            foreach (var Value in Data.StaticValues)
                if (UsesCancellation(Value.Type))
                    return true;
            foreach (var Delegate in Data.Delegates)
            {
                if (UsesCancellation(Delegate.ReturnType) || Delegate.Parameters.Any(Parameter => UsesCancellation(Parameter.Type)))
                    return true;
            }
            return false;
        }

        private static string Parameters(IEnumerable<FSTSParameter> Source, bool Async = false)
        {
            var List = Source.ToArray();
            var Trailing = new bool[List.Length];
            for (int Index = List.Length - 1; Index >= 0; --Index)
            {
                if (List[Index].Optional || (Async && List[Index].Type.Kind == FTSTypeKind.CancellationToken))
                    Trailing[Index] = true;
                else
                    break;
            }
            return string.Join(", ", List.Select((Parameter, Index) =>
            {
                bool bOptional = Trailing[Index] || Parameter.Optional;
                string Type = Parameter.Type.Kind == FTSTypeKind.CancellationToken
                    ? (bOptional ? "CancellationInput" : "CancellationInput | undefined")
                    : Parameter.Type.TSType;
                return Parameter.Name + (bOptional ? "?" : "") + ": " + Type;
            }));
        }

        private const string AbortSignalDeclaration =
            """
            export interface AbortSignalLike {
                readonly aborted: boolean;
                addEventListener(type: "abort", listener: () => void): void;
                removeEventListener(type: "abort", listener: () => void): void;
            }
            """;

        private const string CancellationTokenDeclaration =
            """
            export class CancellationToken {
                private constructor();
                readonly cancelled: boolean;
            }
            """;

        private const string CancellationSourceDeclaration =
            """
            export class CancellationSource implements Disposable {
                constructor();
                readonly token: CancellationToken;
                readonly cancelled: boolean;
                cancel(): void;
                dispose(): void;
                [Symbol.dispose](): void;
            }
            """;

        private const string CancellationInputDeclaration =
            "export type CancellationInput = CancellationToken | AbortSignalLike;";

        private static string ReturnType(FSType Type, bool Async) => Async ? $"Promise<{Type.TSType}>" : Type.TSType;

        private static string MethodDocumentation(FSTSMethod Method) =>
            Documentation(Method.Description) +
            string.Concat(Method.Parameters.Select(Parameter => $"/// @param {Parameter.Name}\n"));

        private static string FunctionDocumentation(FSTSFunction Function) =>
            Documentation(Function.Description) +
            string.Concat(Function.Parameters.Select(Parameter => $"/// @param {Parameter.Name}\n"));

        private static string DelegateClass(FDelegateModel Delegate) =>
            Delegate.Multicast ? (Delegate.EventOnly ? "EventDelegate" : "MulticastDelegate") : "Delegate";

        private static string DelegateDeclaration(FDelegateModel Delegate)
        {
            string Signature = "(" + string.Join(", ", Delegate.Parameters.Select(Parameter =>
                $"{Parameter.Name}: {Parameter.Type.TSType}")) + ") => " + Delegate.ReturnType.TSType;
            return Documentation(Delegate.Description) +
                $"export type {Delegate.Name} = {DelegateClass(Delegate)}<{Signature}>;";
        }

        private sealed record ExternalImport(string Specifier, string Alias);

        private static string DeriveAlias(string Specifier)
        {
            string Name = Path.GetFileName(Specifier);
            int Dot = Name.LastIndexOf('.');
            if (Dot > 0)
                Name = Name[..Dot];
            Name = Regex.Replace(Name, @"[^A-Za-z0-9_]", "_");
            if (Name.Length == 0 || char.IsDigit(Name[0]))
                Name = "_" + Name;
            return Name;
        }

        private static FSType NormalizeExternal(FSType Type)
        {
            bool bChanged = false;
            FSType New = Type;
            if (Type.Element != null)
            {
                var Child = NormalizeExternal(Type.Element);
                if (!ReferenceEquals(Child, Type.Element))
                {
                    New = New with { Element = Child };
                    bChanged = true;
                }
            }
            if (Type.Key != null)
            {
                var Child = NormalizeExternal(Type.Key);
                if (!ReferenceEquals(Child, Type.Key))
                {
                    New = New with { Key = Child };
                    bChanged = true;
                }
            }
            if (Type.Value != null)
            {
                var Child = NormalizeExternal(Type.Value);
                if (!ReferenceEquals(Child, Type.Value))
                {
                    New = New with { Value = Child };
                    bChanged = true;
                }
            }
            if (Type.Alternatives != null)
            {
                var Alternatives = Type.Alternatives.Select(NormalizeExternal).ToArray();
                if (!Alternatives.SequenceEqual(Type.Alternatives))
                {
                    New = New with { Alternatives = Alternatives };
                    bChanged = true;
                }
            }
            if (New.External && (New.ExternalImports == null || New.ExternalImports.Length == 0) &&
                !string.IsNullOrEmpty(New.ImportSpecifier))
            {
                string Alias = !string.IsNullOrEmpty(New.ExternalModule)
                    ? New.ExternalModule
                    : DeriveAlias(New.ImportSpecifier);
                string TSType = New.TSType;
                if (!TSType.StartsWith(Alias + ".", StringComparison.Ordinal))
                    TSType = Alias + "." + TSType;
                New = New with
                {
                    TSType = TSType,
                    ExternalModule = Alias,
                    ExternalImports = [new FExternalImport(Alias, New.ImportSpecifier)]
                };
                bChanged = true;
            }
            if (bChanged)
            {
                string Array(string Element) =>
                    (Element.Contains(" | ", StringComparison.Ordinal) ? "(" + Element + ")" : Element) + "[]";
                switch (New.Kind)
                {
                    case FTSTypeKind.Optional when New.Element != null:
                        New = New with { TSType = New.Element.TSType + " | undefined" };
                        break;
                    case FTSTypeKind.Sequence:
                    case FTSTypeKind.FixedArray when New.Element != null:
                        New = New with { TSType = Array(New.Element!.TSType) };
                        break;
                    case FTSTypeKind.Map when New.Key != null && New.Value != null:
                        New = New with { TSType = $"Map<{New.Key!.TSType}, {New.Value!.TSType}>" };
                        break;
                    case FTSTypeKind.Set when New.Element != null:
                        New = New with { TSType = $"Set<{New.Element!.TSType}>" };
                        break;
                    case FTSTypeKind.Variant when New.Alternatives != null:
                        New = New with { TSType = string.Join(" | ",
                            New.Alternatives.Select(Alternative => Alternative.TSType)) };
                        break;
                }
            }
            return New;
        }

        private static FSTSType NormalizeType(FSTSType Type)
        {
            string? BaseTSType = Type.BaseTSType;
            if (!string.IsNullOrEmpty(Type.BaseImportSpecifier) && !string.IsNullOrEmpty(BaseTSType))
            {
                string Alias = !string.IsNullOrEmpty(Type.BaseExternalModule)
                    ? Type.BaseExternalModule
                    : DeriveAlias(Type.BaseImportSpecifier);
                if (!BaseTSType.StartsWith(Alias + ".", StringComparison.Ordinal))
                    BaseTSType = Alias + "." + BaseTSType;
            }
            return Type with
            {
                BaseTSType = BaseTSType,
                Properties = Type.Properties.Select(Property =>
                    Property with { Type = NormalizeExternal(Property.Type) }).ToImmutableArray(),
                Methods = Type.Methods.Select(Method => Method with
                {
                    ReturnType = NormalizeExternal(Method.ReturnType),
                    Parameters = Method.Parameters.Select(Parameter =>
                        Parameter with { Type = NormalizeExternal(Parameter.Type) }).ToImmutableArray()
                }).ToImmutableArray(),
                Constructors = Type.Constructors.Select(Constructor => Constructor with
                {
                    Parameters = Constructor.Parameters.Select(Parameter =>
                        Parameter with { Type = NormalizeExternal(Parameter.Type) }).ToImmutableArray()
                }).ToImmutableArray(),
                StaticValues = Type.StaticValues.Select(Value =>
                    Value with { Type = NormalizeExternal(Value.Type) }).ToImmutableArray()
            };
        }

        private static FSTSFunction NormalizeFunction(FSTSFunction Function) => Function with
        {
            ReturnType = NormalizeExternal(Function.ReturnType),
            Parameters = Function.Parameters.Select(Parameter =>
                Parameter with { Type = NormalizeExternal(Parameter.Type) }).ToImmutableArray()
        };

        private static FSTypeScriptModule NormalizeModule(FSTypeScriptModule Data) => Data with
        {
            Types = Data.Types.Select(NormalizeType).ToImmutableArray(),
            Functions = Data.Functions.Select(NormalizeFunction).ToImmutableArray(),
            StaticValues = Data.StaticValues.Select(Value =>
                Value with { Type = NormalizeExternal(Value.Type) }).ToImmutableArray(),
            Delegates = Data.Delegates.Select(Delegate => Delegate with
            {
                ReturnType = NormalizeExternal(Delegate.ReturnType),
                Parameters = Delegate.Parameters.Select(Parameter =>
                    Parameter with { Type = NormalizeExternal(Parameter.Type) }).ToImmutableArray()
            }).ToImmutableArray()
        };

        private static void CollectExternalImports(FSType Type, HashSet<ExternalImport> Imports)
        {
            if (Type.External && Type.ExternalImports != null)
            {
                foreach (var Import in Type.ExternalImports)
                    Imports.Add(new ExternalImport(Import.Specifier, Import.Module));
            }
            if (Type.Element != null)
                CollectExternalImports(Type.Element, Imports);
            if (Type.Key != null)
                CollectExternalImports(Type.Key, Imports);
            if (Type.Value != null)
                CollectExternalImports(Type.Value, Imports);
            if (Type.Alternatives != null)
                foreach (var Alternative in Type.Alternatives)
                    CollectExternalImports(Alternative, Imports);
        }

        private static void CollectExternalImports(FSTypeScriptModule Data, IReadOnlyList<FSTSFunction> Functions,
            HashSet<ExternalImport> Imports)
        {
            foreach (var Type in Data.Types)
            {
                if (!string.IsNullOrEmpty(Type.BaseImportSpecifier) && !string.IsNullOrEmpty(Type.BaseTSType))
                {
                    int Dot = Type.BaseTSType.IndexOf('.');
                    string Alias = Dot > 0 ? Type.BaseTSType[..Dot] : Type.BaseTSType;
                    Imports.Add(new ExternalImport(Type.BaseImportSpecifier, Alias));
                }
                foreach (var Property in Type.Properties)
                    CollectExternalImports(Property.Type, Imports);
                foreach (var Method in Type.Methods)
                {
                    CollectExternalImports(Method.ReturnType, Imports);
                    foreach (var Parameter in Method.Parameters)
                        CollectExternalImports(Parameter.Type, Imports);
                }
                foreach (var Constructor in Type.Constructors)
                    foreach (var Parameter in Constructor.Parameters)
                        CollectExternalImports(Parameter.Type, Imports);
                foreach (var Value in Type.StaticValues)
                    CollectExternalImports(Value.Type, Imports);
            }
            foreach (var Function in Functions)
            {
                CollectExternalImports(Function.ReturnType, Imports);
                foreach (var Parameter in Function.Parameters)
                    CollectExternalImports(Parameter.Type, Imports);
            }
            foreach (var Value in Data.StaticValues)
                CollectExternalImports(Value.Type, Imports);
            foreach (var Delegate in Data.Delegates)
            {
                CollectExternalImports(Delegate.ReturnType, Imports);
                foreach (var Parameter in Delegate.Parameters)
                    CollectExternalImports(Parameter.Type, Imports);
            }
        }

        public static TsDeclarationOutput Emit(FSTypeScriptModule Data, IReadOnlyList<FSTSFunction> Functions)
        {
            Data = NormalizeModule(Data);
            Functions = Functions.Select(NormalizeFunction).ToImmutableArray();
            var Declaration = new DeclarationNode();
            AddDeclaration(Declaration, "DelegateHandle",
                "export class DelegateHandle implements Disposable {\n" +
                "    private constructor();\n" +
                "    readonly isValid: boolean;\n" +
                "    dispose(): void;\n" +
                "    [Symbol.dispose](): void;\n" +
                "}");
            AddDeclaration(Declaration, "Delegate",
                "export class Delegate<F extends (...args: any[]) => any> {\n" +
                "    private constructor();\n" +
                "    bind(fn: F): void;\n" +
                "    unbind(): void;\n" +
                "    readonly isBound: boolean;\n" +
                "    execute(...args: Parameters<F>): ReturnType<F>;\n" +
                "    executeIfBound(...args: Parameters<F>): ReturnType<F> extends void ? boolean : ReturnType<F> | undefined;\n" +
                "}");
            AddDeclaration(Declaration, "MulticastDelegate",
                "export class MulticastDelegate<F extends (...args: any[]) => void> {\n" +
                "    private constructor();\n" +
                "    add(fn: F): DelegateHandle;\n" +
                "    remove(handle: DelegateHandle): boolean;\n" +
                "    clear(): void;\n" +
                "    readonly isBound: boolean;\n" +
                "    broadcast(...args: Parameters<F>): void;\n" +
                "}");
            AddDeclaration(Declaration, "EventDelegate",
                "export class EventDelegate<F extends (...args: any[]) => void> {\n" +
                "    private constructor();\n" +
                "    add(fn: F): DelegateHandle;\n" +
                "    remove(handle: DelegateHandle): boolean;\n" +
                "    readonly isBound: boolean;\n" +
                "}");
            bool bUsesCancellation = UsesCancellation(Data, Functions);
            if (bUsesCancellation)
            {
                AddDeclaration(Declaration, "AbortSignalLike", AbortSignalDeclaration);
                AddDeclaration(Declaration, "CancellationToken", CancellationTokenDeclaration);
                AddDeclaration(Declaration, "CancellationSource", CancellationSourceDeclaration);
                AddDeclaration(Declaration, "CancellationInput", CancellationInputDeclaration);
                AddDeclaration(Declaration, "__AgentCancellationTokenCtor",
                    "declare const __AgentCancellationTokenCtor: typeof CancellationToken;");
                AddDeclaration(Declaration, "__AgentCancellationSourceCtor",
                    "declare const __AgentCancellationSourceCtor: typeof CancellationSource;");
            }
            foreach (var Delegate in Data.Delegates)
                AddDeclaration(Declaration, Delegate.TSPath, DelegateDeclaration(Delegate));
            foreach (var Type in Data.Types)
                AddDeclaration(Declaration, Type.TSPath, GenerateTypeDeclaration(Type, Data));
            foreach (var Function in Functions.Where(Function => !Function.StaticMethod))
                AddDeclaration(Declaration, Function.TSPath, FunctionDocumentation(Function) +
                    $"export function {Function.Name}({Parameters(Function.Parameters, Function.Async)}): {ReturnType(Function.ReturnType, Function.Async)};");
            foreach (var Value in Data.StaticValues.Where(Value => Value.OwnerTSPath == null && Value.Constant))
                AddDeclaration(Declaration, Value.TSPath, Documentation(Value.Description) +
                    $"export const {Value.Name}: {Value.Type.TSType};");
            var Dts = new StringBuilder("// Generated by AgentHeaderTool. Do not edit.\n\n");
            var Imports = new HashSet<ExternalImport>();
            CollectExternalImports(Data, Functions, Imports);
            foreach (var Import in Imports
                         .OrderBy(Import => Import.Specifier, StringComparer.Ordinal)
                         .ThenBy(Import => Import.Alias, StringComparer.Ordinal))
            {
                Dts.AppendLine($"import type * as {Import.Alias} from {Literal(Import.Specifier)};");
            }
            if (Imports.Count > 0)
                Dts.AppendLine();
            EmitNode(Dts, Declaration, 0, bUsesCancellation);
            string[] TopLevel = Declaration.Children.Keys.Concat(Declaration.Declarations
                .Select(Line => Regex.Match(Line, @"export (?:declare )?(?:abstract )?(?:class|const|let|function) ([A-Za-z_$][A-Za-z0-9_$]*)").Groups[1].Value)
                .Where(Name => Name.Length > 0)).Distinct(StringComparer.Ordinal).ToArray();
            return new(Dts.ToString(), TopLevel);
        }

        private static string ReadOnlyViewName(string TypePath)
        {
            int Dot = TypePath.LastIndexOf('.');
            string Prefix = Dot < 0 ? "" : TypePath[..Dot];
            string Name = Dot < 0 ? TypePath : TypePath[(Dot + 1)..];
            return (Prefix.Length == 0 ? "" : Prefix + ".") + "ReadOnly" + Name;
        }

        private static string GenerateTypeDeclaration(FSTSType Type, FSTypeScriptModule Data)
        {
            var Result = new StringBuilder(Documentation(Type.Description));
            if (Type.Kind == "Enum")
            {
                Result.AppendLine($"export const {Type.Name}: {{");
                foreach (var Value in Type.EnumValues)
                    Result.AppendLine($"    readonly {Value.Name}: {Literal(Value.Name)};");
                Result.AppendLine("};");
                Result.AppendLine($"export type {Type.Name} = (typeof {Type.Name})[keyof typeof {Type.Name}];");
                return Result.ToString();
            }
            if (Type.Kind == "Struct")
            {
                Result.AppendLine($"export interface {Type.Name} {{");
                foreach (var Property in Type.Properties.Where(Property => !Property.Static))
                {
                    Result.Append(IndentDocumentation(Documentation(Property.Description), 4));
                    Result.AppendLine($"    {(Property.ReadOnly ? "readonly " : "")}{Property.Name}: {Property.Type.TSType};");
                }
                Result.AppendLine("}");
                var StaticProperties = Type.Properties.Where(Property => Property.Static).ToArray();
                if (StaticProperties.Length > 0)
                {
                    Result.AppendLine($"export namespace {Type.Name} {{");
                    foreach (var Property in StaticProperties)
                        Result.AppendLine($"    export {(Property.ReadOnly ? "const" : "let")} {Property.Name}: {Property.Type.TSType};");
                    Result.AppendLine("}");
                }
                return Result.ToString();
            }

            string BaseClause = string.IsNullOrEmpty(Type.BaseTSType) ? "" : $" extends {Type.BaseTSType}";
            string ReadOnlyBaseClause = string.IsNullOrEmpty(Type.BaseTSType)
                ? ""
                : $" extends {ReadOnlyViewName(Type.BaseTSType)}";
            Result.AppendLine($"export {(Type.IsInterface ? "abstract " : "")}class {Type.Name}{BaseClause} {{");
            if (Type.Constructors.Length == 0)
                Result.AppendLine(Type.IsInterface ? "    protected constructor();" : "    private constructor();");
            var ConstructorSignatures = new List<(string Key, string Signature, bool Optional, bool Protected)>();
            foreach (var Constructor in Type.Constructors)
            {
                string Key = string.Join(",", Constructor.Parameters.Select(Parameter => Parameter.Type.TSType));
                bool bOptional = Constructor.Parameters.Any(Parameter => Parameter.Optional);
                int Existing = ConstructorSignatures.FindIndex(Entry => Entry.Key == Key);
                if (Existing < 0)
                    ConstructorSignatures.Add((Key, Parameters(Constructor.Parameters), bOptional, Constructor.Protected));
                else
                {
                    var Current = ConstructorSignatures[Existing];
                    string Signature = bOptional && !Current.Optional ? Parameters(Constructor.Parameters) : Current.Signature;
                    ConstructorSignatures[Existing] = (Key, Signature, Current.Optional || bOptional,
                        Current.Protected || Constructor.Protected);
                }
            }
            foreach (var Constructor in ConstructorSignatures)
                Result.AppendLine($"    {(Constructor.Protected ? "protected " : "")}constructor({Constructor.Signature});");
            foreach (var Property in Type.Properties.Where(Property => !Property.Static))
            {
                Result.Append(IndentDocumentation(Documentation(Property.Description), 4));
                Result.AppendLine($"    {(Property.ReadOnly ? "readonly " : "")}{Property.Name}: {Property.Type.TSType};");
            }
            foreach (var Method in Type.Methods)
            {
                Result.Append(IndentDocumentation(MethodDocumentation(Method), 4));
                string Abstract = Type.IsInterface && !Method.Static ? "abstract " : "";
                Result.AppendLine($"    {Abstract}{Method.Name}({Parameters(Method.Parameters, Method.Async)}): {ReturnType(Method.ReturnType, Method.Async)};");
            }
            foreach (var Method in Data.Functions.Where(Function => Function.StaticMethod && Function.OwnerNativeName == Type.NativeName))
            {
                Result.Append(IndentDocumentation(FunctionDocumentation(Method), 4));
                Result.AppendLine($"    static {Method.Name}({Parameters(Method.Parameters, Method.Async)}): {ReturnType(Method.ReturnType, Method.Async)};");
            }
            foreach (var Value in Data.StaticValues.Where(Value => Value.NativeOwner == Type.NativeName))
            {
                Result.Append(IndentDocumentation(Documentation(Value.Description), 4));
                Result.AppendLine($"    static {(Value.ReadOnly ? "readonly " : "")}{Value.Name}: {Value.Type.TSType};");
            }
            Result.AppendLine("    dispose(): void;");
            Result.AppendLine("    [Symbol.dispose](): void;");
            Result.AppendLine("}");
            Result.AppendLine();
            Result.AppendLine($"export interface ReadOnly{Type.Name}{ReadOnlyBaseClause} {{");
            foreach (var Property in Type.Properties.Where(Property => !Property.Static))
                Result.AppendLine($"    readonly {Property.Name}: {Property.Type.TSType};");
            foreach (var Method in Type.Methods.Where(Method => Method.Const))
                Result.AppendLine($"    {Method.Name}({Parameters(Method.Parameters, Method.Async)}): {ReturnType(Method.ReturnType, Method.Async)};");
            Result.AppendLine("    dispose(): void;");
            Result.AppendLine("    [Symbol.dispose](): void;");
            Result.AppendLine("}");
            return Result.ToString();
        }

        private static void AddDeclaration(DeclarationNode Root, string Path, string Declaration)
        {
            string[] Parts = Path.Split('.');
            var Node = Root;
            foreach (string Part in Parts[..^1])
            {
                if (!Node.Children.TryGetValue(Part, out var Child))
                {
                    Child = new DeclarationNode();
                    Node.Children.Add(Part, Child);
                }
                Node = Child;
            }
            Node.Declarations.Add(Declaration);
        }

        private static void EmitNode(StringBuilder Output, DeclarationNode Node, int Indent, bool bUsesCancellation)
        {
            string Pad = new(' ', Indent);
            foreach (var Child in Node.Children)
            {
                Output.AppendLine($"{Pad}export namespace {Child.Key} {{");
                if (bUsesCancellation)
                {
                    Output.AppendLine($"{Pad}    export const CancellationToken: typeof __AgentCancellationTokenCtor;");
                    Output.AppendLine($"{Pad}    export const CancellationSource: typeof __AgentCancellationSourceCtor;");
                }
                EmitNode(Output, Child.Value, Indent + 4, bUsesCancellation);
                Output.AppendLine($"{Pad}}}");
                Output.AppendLine();
            }
            foreach (string Declaration in Node.Declarations)
            {
                foreach (string Line in Declaration.TrimEnd('\n', '\r').Split('\n'))
                    Output.AppendLine(Pad + Line);
                Output.AppendLine();
            }
        }
    }
}
