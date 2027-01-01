using AgentEngine.ReflectionCodeGen;
using Microsoft.VisualStudio.TestTools.UnitTesting;

namespace ReflectionCodeGen.Tests
{
    [TestClass]
    public sealed class FrontendTests
    {
        [TestMethod]
        public void ParsesBlockDocumentationBeforeMarker()
        {
            string Prefix = "    /**\n     * Imports an asset.\n     * @param Asset input\n     */\n    ";

            Assert.AreEqual("Imports an asset.", DocCommentParser.Parse(Prefix));
        }

        [TestMethod]
        public void ParsesTrailingLineDocumentation()
        {
            string Prefix = "    /// First line\n    /// Second line\n    ";

            Assert.AreEqual("First line\nSecond line", DocCommentParser.Parse(Prefix));
        }

        [TestMethod]
        public void DropsDocumentationWhenCodeBreaksAdjacency()
        {
            string Prefix = "    /// Detached\n    int Value;\n    ";

            Assert.AreEqual("", DocCommentParser.Parse(Prefix));
        }

        [TestMethod]
        public void SplitsOptionsWithQuotedComma()
        {
            CollectionAssert.AreEqual(
                new[] { "CLIImport", "CLIDefault(To=\"Project, Assets\")" },
                MacroAttributeParser.SplitOptions("CLIImport, CLIDefault(To=\"Project, Assets\")"));
        }

        [TestMethod]
        public void RejectsUnbalancedOptions()
        {
            Assert.IsNull(MacroAttributeParser.SplitOptions("CLIDefault(To=\"unterminated)"));
        }

        [TestMethod]
        public void ParsesTypeScriptOptions()
        {
            var Diagnostics = new DiagnosticBag();
            var Options = MacroAttributeParser.Parse("AGENT_FUNCTION", "TSExport, TSName=\"renamed\"",
                Diagnostics, new SourceLocation("Test.h", 1, 1));

            Assert.IsNotNull(Options);
            Assert.IsTrue(Options.TSExport);
            Assert.AreEqual("renamed", Options.TSName);
            Assert.IsFalse(Diagnostics.HasErrors);
        }

        [TestMethod]
        public void ReportsUnknownOptionCode()
        {
            var Diagnostics = new DiagnosticBag();
            var Options = MacroAttributeParser.Parse("AGENT_FUNCTION", "TSExport, Nope",
                Diagnostics, new SourceLocation("Test.h", 2, 3));

            Assert.IsNull(Options);
            Assert.AreEqual(1, Diagnostics.ErrorCount);
            Assert.AreEqual(DiagnosticCodes.UnknownAnnotationOption, Diagnostics.Items[0].Code);
            StringAssert.Contains(Diagnostics.Items[0].Format(), "Test.h:2:3: error [AHT1005]");
        }

        [TestMethod]
        public void ReportsDuplicateOptionCode()
        {
            var Diagnostics = new DiagnosticBag();
            var Options = MacroAttributeParser.Parse("AGENT_FUNCTION", "TSExport, TSExport",
                Diagnostics, new SourceLocation("Test.h", 1, 1));

            Assert.IsNull(Options);
            Assert.AreEqual(DiagnosticCodes.DuplicateAnnotationOption, Diagnostics.Items[0].Code);
        }

        [TestMethod]
        public void ReportsTypeScriptOptionCombinationCode()
        {
            var Diagnostics = new DiagnosticBag();
            var Options = MacroAttributeParser.Parse("AGENT_PROPERTY", "TSExport, TSReadOnly, TSReadWrite",
                Diagnostics, new SourceLocation("Test.h", 1, 1));

            Assert.IsNull(Options);
            Assert.AreEqual(DiagnosticCodes.InvalidTypeScriptOption, Diagnostics.Items[0].Code);
        }

        [TestMethod]
        public void ReportsInvalidTypeScriptIdentifierCode()
        {
            var Diagnostics = new DiagnosticBag();
            var Options = MacroAttributeParser.Parse("AGENT_FUNCTION", "TSExport, TSName=\"not-valid\"",
                Diagnostics, new SourceLocation("Test.h", 1, 1));

            Assert.IsNull(Options);
            Assert.AreEqual(DiagnosticCodes.InvalidTypeScriptIdentifier, Diagnostics.Items[0].Code);
        }

        [TestMethod]
        public void ParsesDelegateEventOption()
        {
            var Diagnostics = new DiagnosticBag();
            var Options = MacroAttributeParser.Parse("AGENT_DELEGATE", "TSExport, TSEvent",
                Diagnostics, new SourceLocation("Test.h", 1, 1));

            Assert.IsNotNull(Options);
            Assert.IsTrue(Options.TSExport);
            Assert.IsTrue(Options.TSEvent);
            Assert.IsFalse(Diagnostics.HasErrors);
        }

        [TestMethod]
        public void ParsesAsyncAndThreadSafeOptions()
        {
            var Diagnostics = new DiagnosticBag();
            var Options = MacroAttributeParser.Parse("AGENT_FUNCTION", "TSExport, TSAsync, TSThreadSafe",
                Diagnostics, new SourceLocation("Test.h", 1, 1));

            Assert.IsNotNull(Options);
            Assert.IsTrue(Options.TSAsync);
            Assert.IsTrue(Options.TSThreadSafe);
            Assert.IsFalse(Diagnostics.HasErrors);
        }

        [TestMethod]
        public void RejectsAsyncOnDelegate()
        {
            var Diagnostics = new DiagnosticBag();
            var Options = MacroAttributeParser.Parse("AGENT_DELEGATE", "TSExport, TSAsync",
                Diagnostics, new SourceLocation("Test.h", 1, 1));

            Assert.IsNull(Options);
            Assert.AreEqual(DiagnosticCodes.InvalidTypeScriptOption, Diagnostics.Items[0].Code);
        }

        [TestMethod]
        public void RejectsEventOptionWithoutExport()
        {
            var Diagnostics = new DiagnosticBag();
            var Options = MacroAttributeParser.Parse("AGENT_DELEGATE", "TSEvent",
                Diagnostics, new SourceLocation("Test.h", 1, 1));

            Assert.IsNull(Options);
            Assert.AreEqual(DiagnosticCodes.InvalidTypeScriptOption, Diagnostics.Items[0].Code);
        }

        [TestMethod]
        public void RejectsEventOptionOnNonDelegateMacro()
        {
            var Diagnostics = new DiagnosticBag();
            var Options = MacroAttributeParser.Parse("AGENT_FUNCTION", "TSExport, TSEvent",
                Diagnostics, new SourceLocation("Test.h", 1, 1));

            Assert.IsNull(Options);
            Assert.AreEqual(DiagnosticCodes.InvalidTypeScriptOption, Diagnostics.Items[0].Code);
        }

        [TestMethod]
        public void ParsesEventOptionOnProperty()
        {
            var Diagnostics = new DiagnosticBag();
            var Options = MacroAttributeParser.Parse("AGENT_PROPERTY", "TSExport, TSEvent",
                Diagnostics, new SourceLocation("Test.h", 1, 1));

            Assert.IsNotNull(Options);
            Assert.IsTrue(Options.TSExport);
            Assert.IsTrue(Options.TSEvent);
            Assert.IsFalse(Diagnostics.HasErrors);
        }

        [TestMethod]
        public void RejectsEventWithReadWriteOnProperty()
        {
            var Diagnostics = new DiagnosticBag();
            var Options = MacroAttributeParser.Parse("AGENT_PROPERTY", "TSExport, TSReadWrite, TSEvent",
                Diagnostics, new SourceLocation("Test.h", 1, 1));

            Assert.IsNull(Options);
            Assert.AreEqual(DiagnosticCodes.InvalidTypeScriptOption, Diagnostics.Items[0].Code);
        }

        [TestMethod]
        public void ParsesInterfaceOptions()
        {
            var Diagnostics = new DiagnosticBag();
            var Options = MacroAttributeParser.Parse("AGENT_INTERFACE", "TSExport, TSName=\"Contract\"",
                Diagnostics, new SourceLocation("Test.h", 1, 1));

            Assert.IsNotNull(Options);
            Assert.IsTrue(Options.TSExport);
            Assert.AreEqual("Contract", Options.TSName);
            Assert.IsFalse(Diagnostics.HasErrors);
        }

        [TestMethod]
        public void RejectsSubclassableOnInterface()
        {
            var Diagnostics = new DiagnosticBag();
            var Options = MacroAttributeParser.Parse("AGENT_INTERFACE", "TSExport, TSSubclassable",
                Diagnostics, new SourceLocation("Test.h", 1, 1));

            Assert.IsNull(Options);
            Assert.AreEqual(DiagnosticCodes.InvalidTypeScriptOption, Diagnostics.Items[0].Code);
        }

        [TestMethod]
        public void ReportsMalformedOptionsCode()
        {
            var Diagnostics = new DiagnosticBag();
            var Options = MacroAttributeParser.Parse("AGENT_FUNCTION", "CLIDefault(To=\"unterminated)",
                Diagnostics, new SourceLocation("Test.h", 1, 1));

            Assert.IsNull(Options);
            Assert.AreEqual(DiagnosticCodes.MalformedAnnotationOptions, Diagnostics.Items[0].Code);
        }
    }
}
