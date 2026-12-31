using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>生成 C++ 文本时共享的字面量、类型和 CLI 值格式化；不拥有业务规则。</summary>
    internal static class CppFormat
    {
        private static readonly JsonSerializerOptions LiteralOptions = new()
        {
            Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping
        };

        public static string Literal(string Text) => JsonSerializer.Serialize(Text, LiteralOptions);

        public static string Flag(string Name) =>
            "--" + Regex.Replace(Name, "([a-z0-9])([A-Z])", "$1-$2").ToLowerInvariant();

        public static string ValueType(FValueKind Kind) => Kind switch
        {
            FValueKind.Boolean => "AgentEngine::ValueType::Boolean",
            FValueKind.Integer => "AgentEngine::ValueType::Integer",
            FValueKind.Number => "AgentEngine::ValueType::Number",
            FValueKind.Enum => "AgentEngine::ValueType::Enum",
            FValueKind.Object => "AgentEngine::ValueType::Object",
            _ => "AgentEngine::ValueType::String"
        };

        public static string ValueTypeName(string NativeType)
        {
            string Result = NativeType.Trim();
            if (Result.StartsWith("const ", StringComparison.Ordinal))
                Result = Result[6..].TrimStart();
            if (Result.EndsWith('&'))
                Result = Result[..^1].TrimEnd();
            return Result;
        }

        public static string StringList(IEnumerable<string> Values) =>
            "{" + string.Join(", ", Values.Select(Literal)) + "}";

        public static string EnumValues(string NativeType, IEnumerable<string> Values)
        {
            string Type = "::" + ValueTypeName(NativeType);
            var Items = Values.Select(Name => $"{{{Literal(Name)}, {Type}::{Name}}}");
            return $"std::array<std::pair<std::string_view, {Type}>, {Values.Count()}>{{{{{string.Join(", ", Items)}}}}}";
        }

        public static string ResultFormatter(FResult Result)
        {
            if (Result.bReturnsVoid || Result.Kind == FValueKind.String)
                return "";
            if (Result.Kind is FValueKind.Integer or FValueKind.Number)
            {
                string Function = Result.Kind == FValueKind.Integer ? "FormatInteger" : "FormatNumber";
                return $", [](auto Value) {{ return AgentEngine::Detail::{Function}(Value); }}";
            }
            if (Result.Kind == FValueKind.Boolean)
                return ", [](bool Value) { return Value ? \"true\" : \"false\"; }";
            string Type = "::" + ValueTypeName(Result.NativeType);
            var Cases = new StringBuilder();
            foreach (string Name in Result.EnumValues)
                Cases.Append($"if (Value == {Type}::{Name}) return {Literal(Name)}; ");
            return $", [](auto Value) {{ {Cases}return \"null\"; }}";
        }

        public static string FormatPairs(IEnumerable<(string Name, string Value)> Items) =>
            "{" + string.Join(", ", Items.Select(Item => $"{{{Literal(Item.Name)}, {Literal(Item.Value)}}}")) + "}";
    }
}
