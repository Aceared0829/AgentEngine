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
            FValueKind.Structured => "AgentEngine::ValueType::Structured",
            _ => "AgentEngine::ValueType::String"
        };

        /// <summary>生成可实例化的 C++ 类型名。const 与引用留给反射 JSON 的 remove_cvref。</summary>
        public static string CppType(string NativeType)
        {
            string Type = NativeType.Trim();
            if (Type.Length == 0 || IsFundamental(Type) || Type.StartsWith("::", StringComparison.Ordinal) ||
                Type.StartsWith("const ", StringComparison.Ordinal) ||
                Type.StartsWith("volatile ", StringComparison.Ordinal))
                return Type;
            return "::" + Type;
        }

        private static bool IsFundamental(string Type)
        {
            string[] Words = Type.Split(' ', StringSplitOptions.RemoveEmptyEntries);
            string[] Allowed = ["signed", "unsigned", "short", "long", "int", "char", "bool", "float", "double",
                "void", "wchar_t", "char8_t", "char16_t", "char32_t"];
            return Words.Length > 0 && Words.All(Word => Allowed.Contains(Word));
        }

        public static string SchemaCall(string NativeType) =>
            $"AgentEngine::BuildJsonSchema<{DeclarableType(NativeType)}>()";

        public static string RegistrySchemaCall(string NativeType) =>
            $"AgentEngine::BuildJsonSchema<{DeclarableType(NativeType)}>(*Types)";

        /// <summary>去掉顶层 const、volatile 和引用，得到可以按值 FromJson 的类型。</summary>
        public static string DeclarableType(string NativeType)
        {
            string Type = NativeType.Trim();
            bool bChanged = true;
            while (bChanged && Type.Length > 0)
            {
                bChanged = false;
                if (Type.StartsWith("const ", StringComparison.Ordinal))
                {
                    Type = Type[6..].TrimStart();
                    bChanged = true;
                }
                else if (Type.StartsWith("volatile ", StringComparison.Ordinal))
                {
                    Type = Type[9..].TrimStart();
                    bChanged = true;
                }
                if (EndsAtDepthZero(Type, "&&"))
                {
                    Type = Type[..^2].TrimEnd();
                    bChanged = true;
                }
                else if (EndsAtDepthZero(Type, "&"))
                {
                    Type = Type[..^1].TrimEnd();
                    bChanged = true;
                }
                else if (EndsAtDepthZero(Type, "const"))
                {
                    Type = Type[..^5].TrimEnd();
                    bChanged = true;
                }
                else if (EndsAtDepthZero(Type, "volatile"))
                {
                    Type = Type[..^8].TrimEnd();
                    bChanged = true;
                }
            }
            return CppType(Type);
        }

        private static bool EndsAtDepthZero(string Type, string Suffix)
        {
            if (!Type.EndsWith(Suffix, StringComparison.Ordinal))
                return false;
            int Start = Type.Length - Suffix.Length;
            if (Start > 0 && !char.IsWhiteSpace(Type[Start - 1]) && Suffix is "const" or "volatile")
                return false;
            int Depth = 0;
            for (int Index = 0; Index < Start; ++Index)
            {
                if (Type[Index] == '<')
                    ++Depth;
                else if (Type[Index] == '>' && Depth > 0)
                    --Depth;
            }
            return Depth == 0;
        }


        public static string ValueTypeName(string NativeType)
        {
            string Result = NativeType.Trim();
            bool bChanged = true;
            while (bChanged && Result.Length > 0)
            {
                bChanged = false;
                if (Result.StartsWith("const ", StringComparison.Ordinal))
                {
                    Result = Result[6..].TrimStart();
                    bChanged = true;
                }
                else if (Result.StartsWith("volatile ", StringComparison.Ordinal))
                {
                    Result = Result[9..].TrimStart();
                    bChanged = true;
                }
                if (Result.EndsWith("&&", StringComparison.Ordinal))
                {
                    Result = Result[..^2].TrimEnd();
                    bChanged = true;
                }
                else if (Result.EndsWith('&'))
                {
                    Result = Result[..^1].TrimEnd();
                    bChanged = true;
                }
                else if (EndsAtDepthZero(Result, "const"))
                {
                    Result = Result[..^5].TrimEnd();
                    bChanged = true;
                }
                else if (EndsAtDepthZero(Result, "volatile"))
                {
                    Result = Result[..^8].TrimEnd();
                    bChanged = true;
                }
            }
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
            if (Result.bReturnsVoid || Result.Kind == FValueKind.String || Result.Kind == FValueKind.Structured)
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

        public static string FormatPairs(IEnumerable<FEnumValue> Items) =>
            "{" + string.Join(", ", Items.Select(Item => $"{{{Literal(Item.Name)}, {Literal(Item.Value)}}}")) + "}";
    }
}
