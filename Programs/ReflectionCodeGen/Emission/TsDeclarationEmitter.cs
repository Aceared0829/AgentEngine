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

        private static string Parameters(IEnumerable<FSTSParameter> Parameters) =>
            string.Join(", ", Parameters.Select(Parameter => Parameter.Name + (Parameter.Optional ? "?" : "") + ": " + Parameter.Type.TSType));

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

        private sealed record ExternalImport(string Specifier, string Name);

        private static IEnumerable<string> ExternalTopLevelNames(string TSType)
        {
            var First = Regex.Match(TSType, @"^\s*([A-Za-z_$][A-Za-z0-9_$]*)");
            if (First.Success)
                yield return First.Groups[1].Value;
            // 委托的函数字面量会引用上游其他类型（例如 Types.Mode），这些命名空间也必须导入。
            foreach (Match Match in Regex.Matches(TSType,
                @"(?<![A-Za-z0-9_$])([A-Za-z_$][A-Za-z0-9_$]*)\.[A-Za-z_$]"))
                yield return Match.Groups[1].Value;
        }

        private static void CollectExternalImports(FSType Type, HashSet<ExternalImport> Imports)
        {
            if (Type.External && !string.IsNullOrEmpty(Type.ImportSpecifier))
            {
                foreach (string Name in ExternalTopLevelNames(Type.TSType))
                    Imports.Add(new ExternalImport(Type.ImportSpecifier, Name));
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
                    foreach (string Name in ExternalTopLevelNames(Type.BaseTSType))
                        Imports.Add(new ExternalImport(Type.BaseImportSpecifier, Name));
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
            foreach (var Delegate in Data.Delegates)
                AddDeclaration(Declaration, Delegate.TSPath, DelegateDeclaration(Delegate));
            foreach (var Type in Data.Types)
                AddDeclaration(Declaration, Type.TSPath, GenerateTypeDeclaration(Type, Data));
            foreach (var Function in Functions.Where(Function => !Function.StaticMethod))
                AddDeclaration(Declaration, Function.TSPath, FunctionDocumentation(Function) +
                    $"export function {Function.Name}({Parameters(Function.Parameters)}): {ReturnType(Function.ReturnType, Function.Async)};");
            foreach (var Value in Data.StaticValues.Where(Value => Value.OwnerTSPath == null && Value.Constant))
                AddDeclaration(Declaration, Value.TSPath, Documentation(Value.Description) +
                    $"export const {Value.Name}: {Value.Type.TSType};");
            var Dts = new StringBuilder("// Generated by AgentHeaderTool. Do not edit.\n\n");
            var Imports = new HashSet<ExternalImport>();
            CollectExternalImports(Data, Functions, Imports);
            foreach (var Group in Imports.GroupBy(Import => Import.Specifier, StringComparer.Ordinal)
                         .OrderBy(Group => Group.Key, StringComparer.Ordinal))
            {
                string Names = string.Join(", ", Group.Select(Import => Import.Name)
                    .Distinct(StringComparer.Ordinal).OrderBy(Name => Name, StringComparer.Ordinal));
                Dts.AppendLine($"import type {{ {Names} }} from {Literal(Group.Key)};");
            }
            if (Imports.Count > 0)
                Dts.AppendLine();
            EmitNode(Dts, Declaration, 0);
            string[] TopLevel = Declaration.Children.Keys.Concat(Declaration.Declarations
                .Select(Line => Regex.Match(Line, @"export (?:declare )?(?:abstract )?(?:class|const|let|function) ([A-Za-z_$][A-Za-z0-9_$]*)").Groups[1].Value)
                .Where(Name => Name.Length > 0)).Distinct(StringComparer.Ordinal).ToArray();
            return new(Dts.ToString(), TopLevel);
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
                Result.AppendLine($"    {Abstract}{Method.Name}({Parameters(Method.Parameters)}): {ReturnType(Method.ReturnType, Method.Async)};");
            }
            foreach (var Method in Data.Functions.Where(Function => Function.StaticMethod && Function.OwnerNativeName == Type.NativeName))
            {
                Result.Append(IndentDocumentation(FunctionDocumentation(Method), 4));
                Result.AppendLine($"    static {Method.Name}({Parameters(Method.Parameters)}): {ReturnType(Method.ReturnType, Method.Async)};");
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
            Result.AppendLine($"export interface ReadOnly{Type.Name} {{");
            foreach (var Property in Type.Properties.Where(Property => !Property.Static))
                Result.AppendLine($"    readonly {Property.Name}: {Property.Type.TSType};");
            foreach (var Method in Type.Methods.Where(Method => Method.Const))
                Result.AppendLine($"    {Method.Name}({Parameters(Method.Parameters)}): {ReturnType(Method.ReturnType, Method.Async)};");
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

        private static void EmitNode(StringBuilder Output, DeclarationNode Node, int Indent)
        {
            string Pad = new(' ', Indent);
            foreach (var Child in Node.Children)
            {
                Output.AppendLine($"{Pad}export namespace {Child.Key} {{");
                EmitNode(Output, Child.Value, Indent + 4);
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
