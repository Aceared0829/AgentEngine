using System.Collections.Immutable;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>CLI 命令的纯内存校验器；负责命令冲突、保留 flag 和结构化类型约束。</summary>
    internal static class CliValidator
    {
        public static void Validate(IReadOnlyList<FCommand> Commands, DiagnosticBag Diagnostics,
            IReadOnlyList<FReflectedType>? Types = null, FExternalMetadata? External = null)
        {
            var KnownStructs = new HashSet<string>(
                (Types ?? []).Where(Type => Type.Kind == "Struct").Select(Type => Type.Name), StringComparer.Ordinal);
            var KnownEnums = new HashSet<string>(
                (Types ?? []).Where(Type => Type.Kind == "Enum").Select(Type => Type.Name), StringComparer.Ordinal);
            if (External != null)
            {
                foreach (var CliType in External.CliTypes)
                {
                    if (CliType.Kind == "Struct")
                        KnownStructs.Add(CliType.NativeName);
                    else if (CliType.Kind == "Enum")
                        KnownEnums.Add(CliType.NativeName);
                }
            }
            foreach (var Group in Commands.GroupBy(Command => (Command.Category, Command.Name)))
            {
                if (Group.Count() > 1)
                {
                    Diagnostics.Error(DiagnosticCodes.DuplicateCommand,
                        SourceLocation.FromOrigin(Group.First().Origin),
                        $"duplicate command ({Group.Key.Category}, {Group.Key.Name}): " +
                        string.Join(", ", Group.Select(Command => Command.Origin)));
                }
            }

            foreach (var Command in Commands)
            {
                var Flags = Command.Parameters.Select(MakeFlag).ToArray();
                if (Flags.Distinct(StringComparer.Ordinal).Count() != Flags.Length ||
                    Flags.Contains("--json", StringComparer.Ordinal) ||
                    Flags.Contains("--input-json", StringComparer.Ordinal))
                {
                    Diagnostics.Error(DiagnosticCodes.InvalidCliFlag,
                        SourceLocation.FromOrigin(Command.Origin),
                        "duplicate or reserved parameter flag");
                }

                for (int Index = 0; Index < Command.ParameterInfo.Length; ++Index)
                {
                    var Parameter = Command.ParameterInfo[Index];
                    if (Parameter.Kind != FValueKind.Structured)
                        continue;
                    if (Parameter.DefaultValue != null &&
                        (!IsJsonText(Parameter.DefaultValue) ||
                         !MatchesShape(Parameter.DefaultValue, Parameter.Shape, Parameter)))
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidCliDefault,
                            SourceLocation.FromOrigin(Command.Origin),
                            $"invalid CLI default for parameter '{Parameter.Name}': structured default does not match the parameter type");
                    }
                    ValidateNode(Parameter.Shape, Command.Origin, $"parameter '{Parameter.Name}'", Diagnostics, true,
                        KnownStructs, KnownEnums);
                }

                if (Command.ResultInfo.Kind == FValueKind.Structured)
                    ValidateNode(Command.ResultInfo.Shape, Command.Origin, "return value", Diagnostics, true,
                        KnownStructs, KnownEnums);
            }
        }

        internal static bool IsJsonText(string Text)
        {
            try
            {
                using JsonDocument Document = JsonDocument.Parse(Text);
                return Document.RootElement.ValueKind != JsonValueKind.Undefined;
            }
            catch (JsonException)
            {
                return false;
            }
        }

        private static bool MatchesShape(string Text, FCliShape? Shape, FParameter Parameter)
        {
            try
            {
                var Stack = new Stack<HashSet<string>>();
                var Reader = new Utf8JsonReader(System.Text.Encoding.UTF8.GetBytes(Text));
                while (Reader.Read())
                {
                    if (Reader.TokenType == JsonTokenType.StartObject)
                        Stack.Push(new HashSet<string>(StringComparer.Ordinal));
                    else if (Reader.TokenType == JsonTokenType.EndObject)
                        Stack.Pop();
                    else if (Reader.TokenType == JsonTokenType.PropertyName &&
                             Stack.Count > 0 && !Stack.Peek().Add(Reader.GetString() ?? ""))
                        return false;
                }
                using JsonDocument Document = JsonDocument.Parse(Text);
                return MatchesElement(Document.RootElement, Shape, Parameter);
            }
            catch (JsonException)
            {
                return false;
            }
        }

        private static bool MatchesElement(JsonElement Element, FCliShape? Shape, FParameter Parameter)
        {
            if (Shape == null)
                return false;
            switch (Shape.Kind)
            {
                case FCliNodeKind.Null:
                    return Element.ValueKind == JsonValueKind.Null;
                case FCliNodeKind.Boolean:
                    return Element.ValueKind is JsonValueKind.True or JsonValueKind.False;
                case FCliNodeKind.Integer:
                    return Element.ValueKind == JsonValueKind.Number &&
                        (Element.TryGetInt64(out _) || Element.TryGetUInt64(out _));
                case FCliNodeKind.Number:
                    return Element.ValueKind == JsonValueKind.Number && Element.TryGetDouble(out double Value) &&
                        double.IsFinite(Value);
                case FCliNodeKind.String:
                case FCliNodeKind.ByteString:
                    return Element.ValueKind == JsonValueKind.String;
                case FCliNodeKind.Enum:
                    return Element.ValueKind == JsonValueKind.String &&
                        (Parameter.EnumValues.Length == 0 ||
                         Parameter.EnumValues.Contains(Element.GetString() ?? "", StringComparer.Ordinal));
                case FCliNodeKind.Optional:
                    return Element.ValueKind == JsonValueKind.Null || MatchesElement(Element, Shape.Element, Parameter);
                case FCliNodeKind.Sequence:
                case FCliNodeKind.Array:
                case FCliNodeKind.Set:
                    if (Element.ValueKind != JsonValueKind.Array)
                        return false;
                    foreach (JsonElement Item in Element.EnumerateArray())
                    {
                        if (!MatchesElement(Item, Shape.Element, Parameter))
                            return false;
                    }
                    return true;
                case FCliNodeKind.Map:
                    if (Element.ValueKind != JsonValueKind.Object)
                        return false;
                    foreach (JsonProperty Property in Element.EnumerateObject())
                    {
                        if (Shape.Key?.Kind == FCliNodeKind.Enum &&
                            !Parameter.EnumValues.Contains(Property.Name, StringComparer.Ordinal))
                            return false;
                        if (!MatchesElement(Property.Value, Shape.Value, Parameter))
                            return false;
                    }
                    return true;
                case FCliNodeKind.Struct:
                    return Element.ValueKind == JsonValueKind.Object;
                case FCliNodeKind.Variant:
                    return AlternativesOf(Shape).Any(Alternative => MatchesElement(Element, Alternative, Parameter));
                default:
                    return false;
            }
        }

        private static void ValidateNode(FCliShape? Shape, string Origin, string Label, DiagnosticBag Diagnostics,
            bool bRoot, IReadOnlySet<string> KnownStructs, IReadOnlySet<string> KnownEnums)
        {
            if (Shape == null || Shape.Kind == FCliNodeKind.Unsupported || (bRoot && !Shape.IsStructuredRoot))
            {
                Diagnostics.Error(DiagnosticCodes.UnsupportedStructuredCliType,
                    SourceLocation.FromOrigin(Origin),
                    Shape?.Detail ?? $"{Label} is not a serializable CLI type");
                return;
            }

            switch (Shape.Kind)
            {
                case FCliNodeKind.Struct when !Shape.Reflected && !KnownStructs.Contains(Shape.NativeType):
                    Diagnostics.Error(DiagnosticCodes.UnsupportedStructuredCliType,
                        SourceLocation.FromOrigin(Origin),
                        Shape.Detail ?? $"unreflected struct '{Shape.NativeType}'");
                    return;
                case FCliNodeKind.Enum when !Shape.Reflected && !KnownEnums.Contains(Shape.NativeType):
                    Diagnostics.Error(DiagnosticCodes.UnsupportedStructuredCliType,
                        SourceLocation.FromOrigin(Origin),
                        $"unregistered enum '{Shape.NativeType}'");
                    return;
                case FCliNodeKind.Map:
                    if (Shape.Key == null ||
                        (Shape.Key.Kind != FCliNodeKind.String &&
                         !(Shape.Key.Kind == FCliNodeKind.Enum && Shape.Key.Reflected)))
                    {
                        Diagnostics.Error(DiagnosticCodes.UnsupportedStructuredCliType,
                            SourceLocation.FromOrigin(Origin),
                            $"map key '{Shape.Key?.NativeType ?? "?"}' must be std::string or a reflected enum");
                    }
                    ValidateNode(Shape.Value, Origin, Label, Diagnostics, false, KnownStructs, KnownEnums);
                    return;
                case FCliNodeKind.Sequence:
                case FCliNodeKind.Array:
                case FCliNodeKind.Set:
                case FCliNodeKind.Optional:
                    ValidateNode(Shape.Element, Origin, Label, Diagnostics, false, KnownStructs, KnownEnums);
                    return;
                case FCliNodeKind.Variant:
                    ValidateVariant(Shape, Origin, Diagnostics, KnownStructs, KnownEnums);
                    return;
            }
        }

        private static ImmutableArray<FCliShape> AlternativesOf(FCliShape Shape) =>
            Shape.Alternatives ?? ImmutableArray<FCliShape>.Empty;

        private static void ValidateVariant(FCliShape Shape, string Origin, DiagnosticBag Diagnostics,
            IReadOnlySet<string> KnownStructs, IReadOnlySet<string> KnownEnums)
        {
            var Seen = new Dictionary<FJsonCategory, string>();
            foreach (var Alternative in AlternativesOf(Shape))
            {
                ValidateNode(Alternative, Origin, $"variant alternative '{Alternative.NativeType}'", Diagnostics, false,
                    KnownStructs, KnownEnums);
                foreach (FJsonCategory Category in Enum.GetValues<FJsonCategory>())
                {
                    if (Category == FJsonCategory.None || (Mask(Alternative) & Category) == 0)
                        continue;
                    if (Seen.TryGetValue(Category, out string? Previous))
                    {
                        Diagnostics.Error(DiagnosticCodes.AmbiguousCliVariant,
                            SourceLocation.FromOrigin(Origin),
                            $"variant alternatives '{Previous}' and '{Alternative.NativeType}' " +
                            $"cannot be distinguished on JSON category '{Category}'");
                    }
                    else
                    {
                        Seen.Add(Category, Alternative.NativeType);
                    }
                }
            }
        }

        private static FJsonCategory Mask(FCliShape? Shape)
        {
            if (Shape == null)
                return FJsonCategory.None;
            return Shape.Kind switch
            {
                FCliNodeKind.Optional when Shape.Element != null => Mask(Shape.Element) | FJsonCategory.Null,
                FCliNodeKind.Variant => AlternativesOf(Shape).Aggregate(FJsonCategory.None,
                    (Value, Alternative) => Value | Mask(Alternative)),
                FCliNodeKind.Null => FJsonCategory.Null,
                FCliNodeKind.Boolean => FJsonCategory.Boolean,
                FCliNodeKind.Integer or FCliNodeKind.Number => FJsonCategory.Number,
                FCliNodeKind.String or FCliNodeKind.Enum or FCliNodeKind.ByteString => FJsonCategory.String,
                FCliNodeKind.Sequence or FCliNodeKind.Array or FCliNodeKind.Set => FJsonCategory.Array,
                FCliNodeKind.Map or FCliNodeKind.Struct => FJsonCategory.Object,
                _ => FJsonCategory.None,
            };
        }

        private static string MakeFlag(string Name) =>
            "--" + Regex.Replace(Name, "([a-z0-9])([A-Z])", "$1-$2").ToLowerInvariant();
    }
}
