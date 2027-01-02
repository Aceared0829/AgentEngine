using System.Collections.Immutable;
using AgentEngine.ReflectionCodeGen;
using Microsoft.VisualStudio.TestTools.UnitTesting;

namespace ReflectionCodeGen.Tests
{
    [TestClass]
    public sealed class StructuredCliTests
    {
        private static FCliShape Node(FCliNodeKind Kind, string Name, bool Reflected = false) =>
            new(Kind, Name, Reflected);

        private static FCliShape VariantOf(params FCliShape[] Alternatives) =>
            new(FCliNodeKind.Variant, "std::variant", Alternatives: Alternatives.ToImmutableArray());

        private static FParameter Parameter(string Name, FValueKind Kind, FCliShape? Shape = null, string? DefaultValue = null) =>
            new(Name, Name, null, Kind, ImmutableArray<string>.Empty, DefaultValue, Shape: Shape);

        private static FCommand Command(FParameter Parameter, FResult? Result = null)
        {
            return new("struct", "save", "Fn", "保存配置。",
                ImmutableArray.Create(Parameter.Name), "Struct.h:4", Result?.bReturnsVoid ?? true,
                ImmutableArray<string?>.Empty, ImmutableArray.Create(Parameter.NativeType),
                Result?.NativeType ?? "void", ImmutableArray.Create(Parameter),
                Result ?? new FResult("void", FValueKind.String, ImmutableArray<string>.Empty, true));
        }

        private static string[] Codes(params FCommand[] Commands)
        {
            var Diagnostics = new DiagnosticBag();
            CliValidator.Validate(Commands, Diagnostics);
            return Diagnostics.Items.Select(Item => Item.Code).ToArray();
        }

        [TestMethod]
        public void ReservedInputJsonFlagIsRejected()
        {
            var Diagnostics = new DiagnosticBag();
            CliValidator.Validate(
            [
                new("struct", "save", "Fn", "", ImmutableArray.Create("InputJson"), "Struct.h:2", true,
                    ImmutableArray<string?>.Empty, ImmutableArray<string>.Empty, "void",
                    ImmutableArray<FParameter>.Empty,
                    new FResult("void", FValueKind.String, ImmutableArray<string>.Empty, true))
            ], Diagnostics);

            CollectionAssert.Contains(Diagnostics.Items.Select(Item => Item.Code).ToArray(), DiagnosticCodes.InvalidCliFlag);
        }

        [TestMethod]
        public void StructuredDefaultMustBeJson()
        {
            var Shape = Node(FCliNodeKind.Struct, "Demo::Retry", true);
            var CodesForInvalid = Codes(Command(Parameter("Config", FValueKind.Structured, Shape, "{")));
            CollectionAssert.Contains(CodesForInvalid, DiagnosticCodes.InvalidCliDefault);

            var CodesForValid = Codes(Command(Parameter("Config", FValueKind.Structured, Shape, "{\"Count\":1}")));
            CollectionAssert.DoesNotContain(CodesForValid, DiagnosticCodes.InvalidCliDefault);
            CollectionAssert.DoesNotContain(CodesForValid, DiagnosticCodes.UnsupportedStructuredCliType);
        }

        [TestMethod]
        public void UnreflectedStructAndBadMapKeyAreRejected()
        {
            var Struct = new FCliShape(FCliNodeKind.Struct, "Demo::Point", false, Detail: "unreflected struct 'Demo::Point'");
            CollectionAssert.Contains(Codes(Command(Parameter("Value", FValueKind.Structured, Struct))),
                DiagnosticCodes.UnsupportedStructuredCliType);

            var Map = new FCliShape(FCliNodeKind.Map, "std::map<int, int>",
                Key: Node(FCliNodeKind.Integer, "int"), Value: Node(FCliNodeKind.Integer, "int"));
            CollectionAssert.Contains(Codes(Command(Parameter("Values", FValueKind.Structured, Map))),
                DiagnosticCodes.UnsupportedStructuredCliType);

            var Nested = new FCliShape(FCliNodeKind.Sequence, "std::vector<void *>",
                Element: new FCliShape(FCliNodeKind.Unsupported, "void *", Detail: "unsupported CLI type 'void *'"));
            CollectionAssert.Contains(Codes(Command(Parameter("Items", FValueKind.Structured, Nested))),
                DiagnosticCodes.UnsupportedStructuredCliType);
        }

        [TestMethod]
        public void VariantCategoryOverlapIsRejected()
        {
            var Number = VariantOf(Node(FCliNodeKind.Integer, "int"), Node(FCliNodeKind.Number, "double"));
            CollectionAssert.Contains(Codes(Command(Parameter("Value", FValueKind.Structured, Number))),
                DiagnosticCodes.AmbiguousCliVariant);

            var Text = VariantOf(Node(FCliNodeKind.String, "std::string"), Node(FCliNodeKind.ByteString, "AgentEngine::FByteBuffer"));
            CollectionAssert.Contains(Codes(Command(Parameter("Value", FValueKind.Structured, Text))),
                DiagnosticCodes.AmbiguousCliVariant);

            var Nullable = VariantOf(
                new FCliShape(FCliNodeKind.Optional, "std::optional<int>", Element: Node(FCliNodeKind.Integer, "int")),
                Node(FCliNodeKind.Null, "std::monostate"));
            var Result = new FResult("std::variant", FValueKind.Structured, ImmutableArray<string>.Empty, false, Nullable);
            CollectionAssert.Contains(Codes(Command(Parameter("Value", FValueKind.Integer), Result)),
                DiagnosticCodes.AmbiguousCliVariant);
        }

        [TestMethod]
        public void DistinctStructuredShapesAreAccepted()
        {
            var Choice = VariantOf(Node(FCliNodeKind.Integer, "int"), Node(FCliNodeKind.String, "std::string"));
            CollectionAssert.DoesNotContain(Codes(Command(Parameter("Value", FValueKind.Structured, Choice))),
                DiagnosticCodes.AmbiguousCliVariant);

            var Items = new FCliShape(FCliNodeKind.Sequence, "std::vector<Demo::Retry>",
                Element: Node(FCliNodeKind.Struct, "Demo::Retry", true));
            var Accepted = Codes(Command(Parameter("Items", FValueKind.Structured, Items)));
            CollectionAssert.DoesNotContain(Accepted, DiagnosticCodes.UnsupportedStructuredCliType);

            var ByName = new FCliShape(FCliNodeKind.Map, "std::map<std::string, int>",
                Key: Node(FCliNodeKind.String, "std::string"), Value: Node(FCliNodeKind.Integer, "int"));
            CollectionAssert.DoesNotContain(Codes(Command(Parameter("Values", FValueKind.Structured, ByName))),
                DiagnosticCodes.UnsupportedStructuredCliType);

            var ByEnum = new FCliShape(FCliNodeKind.Map, "std::map<Demo::Channel, int>",
                Key: Node(FCliNodeKind.Enum, "Demo::Channel", true), Value: Node(FCliNodeKind.Integer, "int"));
            CollectionAssert.DoesNotContain(Codes(Command(Parameter("Values", FValueKind.Structured, ByEnum))),
                DiagnosticCodes.UnsupportedStructuredCliType);
        }

        [TestMethod]
        public void ParamTagsFillParameterDescriptionsOnly()
        {
            string Prefix =
                "/**\n" +
                " * 保存配置。\n" +
                " * 第二行。\n" +
                " * @param Config 配置对象。\n" +
                " *     续行。\n" +
                " * @param Note 备注。\n" +
                " */\n";
            var Comment = DocCommentParser.ParseDetailed(Prefix);
            Assert.AreEqual(DocCommentParser.Parse(Prefix), Comment.Description);
            Assert.AreEqual("保存配置。\n第二行。", Comment.Description);

            var Parameters = new List<FParameter>
            {
                Parameter("Config", FValueKind.Structured, Node(FCliNodeKind.Struct, "Demo::Retry", true)),
                Parameter("Note", FValueKind.String),
                Parameter("Tries", FValueKind.Integer),
            };
            CppHeaderScanner.BindParameterDescriptions(Parameters, Comment);

            StringAssert.Contains(Parameters[0].Description, "配置对象。");
            StringAssert.Contains(Parameters[0].Description, "续行。");
            Assert.AreEqual("备注。", Parameters[1].Description);
            Assert.AreEqual("", Parameters[2].Description);
        }

        [TestMethod]
        public void EmitterWritesStructuredJsonEntrypointsAndDescription()
        {
            var Parameter = new FParameter("Config", "StructuredCli::Retry const &", null, FValueKind.Structured,
                ImmutableArray<string>.Empty, "{\"Count\":1}", Description: "配置对象。\n续行。");
            var Result = new FResult("std::string", FValueKind.String, ImmutableArray<string>.Empty, false);
            var Command = new FCommand("struct", "save", "StructuredCli::Save", "保存配置。",
                ImmutableArray.Create("Config"), "Struct.h:8", false,
                ImmutableArray<string?>.Empty, ImmutableArray.Create(Parameter.NativeType), "std::string",
                ImmutableArray.Create(Parameter), Result);

            string Text = CliEmitter.EmitRegistration("Probe", [Command]);

            StringAssert.Contains(Text, "InvokeJson");
            StringAssert.Contains(Text, "BuildInputSchema");
            StringAssert.Contains(Text, "BuildResultSchema");
            StringAssert.Contains(Text, "AgentEngine::FromJson<::StructuredCli::Retry>");
            Assert.IsFalse(Text.Contains("FromJson<::StructuredCli::Retry const", StringComparison.Ordinal));
            StringAssert.Contains(Text, "AgentEngine::ValueType::Structured");
            StringAssert.Contains(Text, "配置对象。\\n续行。");
            StringAssert.Contains(Text, "Type registry is not set");
        }
    }
}
