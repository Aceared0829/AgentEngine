using AgentEngine.ReflectionCodeGen;
using Microsoft.VisualStudio.TestTools.UnitTesting;

namespace ReflectionCodeGen.Tests
{
    [TestClass]
    public sealed class DiagnosticsTests
    {
        [TestMethod]
        public void FormatsLocationSeverityAndCode()
        {
            var Diagnostic = new Diagnostic(DiagnosticSeverity.Error, DiagnosticCodes.MalformedAnnotationOptions,
                new SourceLocation("Source/Test.h", 12, 7), "malformed options");

            Assert.AreEqual("Source/Test.h:12:7: error [AHT1004]: malformed options", Diagnostic.Format());
        }

        [TestMethod]
        public void FormatsToolLevelDiagnosticWithoutLocation()
        {
            var Diagnostic = new Diagnostic(DiagnosticSeverity.Warning, DiagnosticCodes.InvalidArgument,
                null, "missing value");

            Assert.AreEqual("AgentHeaderTool: warning [AHT1001]: missing value", Diagnostic.Format());
        }

        [TestMethod]
        public void ParsesOriginWithLineAndColumn()
        {
            SourceLocation Location = SourceLocation.FromOrigin("Source/Test.h:12:7");

            Assert.AreEqual("Source/Test.h", Location.File);
            Assert.AreEqual(12, Location.Line);
            Assert.AreEqual(7, Location.Column);
        }

        [TestMethod]
        public void ParsesOriginWithLineOnly()
        {
            SourceLocation Location = SourceLocation.FromOrigin("C:/Source/Test.h:12");

            Assert.AreEqual("C:/Source/Test.h", Location.File);
            Assert.AreEqual(12, Location.Line);
            Assert.AreEqual(1, Location.Column);
        }

        [TestMethod]
        public void SortsByFileLineColumnThenInsertionOrder()
        {
            var Diagnostics = new DiagnosticBag();
            Diagnostics.Error("AHT3002", new SourceLocation("B.h", 2, 1), "b2");
            Diagnostics.Error("AHT3002", new SourceLocation("A.h", 3, 4), "a3");
            Diagnostics.Error("AHT3002", new SourceLocation("A.h", 3, 4), "a3-second");
            Diagnostics.Warning("AHT3004", new SourceLocation("A.h", 1, 1), "a1");

            var Sorted = Diagnostics.Sorted();

            CollectionAssert.AreEqual(
                new[] { "a1", "a3", "a3-second", "b2" },
                Sorted.Select(Item => Item.Message).ToArray());
        }

        [TestMethod]
        public void TracksSeverityCountsAndErrors()
        {
            var Diagnostics = new DiagnosticBag();
            Diagnostics.Note("AHT1001", null, "note");
            Diagnostics.Warning("AHT1001", null, "warning");

            Assert.IsFalse(Diagnostics.HasErrors);
            Assert.AreEqual(0, Diagnostics.ErrorCount);
            Assert.AreEqual(1, Diagnostics.WarningCount);

            Diagnostics.Error("AHT1002", null, "error");

            Assert.IsTrue(Diagnostics.HasErrors);
            Assert.AreEqual(1, Diagnostics.ErrorCount);
        }

        [TestMethod]
        public void WritesAllDiagnosticsToWriter()
        {
            var Diagnostics = new DiagnosticBag();
            Diagnostics.Error("AHT1002", new SourceLocation("Test.h", 1, 2), "bad");
            Diagnostics.Warning("AHT3004", new SourceLocation("Test.h", 2, 1), "warn");
            using var Writer = new StringWriter();

            Diagnostics.WriteTo(Writer);

            StringAssert.Contains(Writer.ToString(), "Test.h:1:2: error [AHT1002]: bad");
            StringAssert.Contains(Writer.ToString(), "Test.h:2:1: warning [AHT3004]: warn");
        }
    }
}
