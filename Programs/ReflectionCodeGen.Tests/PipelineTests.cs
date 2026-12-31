using System.Collections.Immutable;
using AgentEngine.ReflectionCodeGen;
using Microsoft.VisualStudio.TestTools.UnitTesting;

namespace ReflectionCodeGen.Tests
{
    [TestClass]
    public sealed class PipelineTests
    {
        private sealed class FakeScanner : IHeaderScanner
        {
            private int Active;
            public int MaxActive;
            public bool IncludeDiagnostics;

            public HeaderScanResult Scan(HeaderScanRequest Request)
            {
                int Current = Interlocked.Increment(ref Active);
                while (true)
                {
                    int Seen = Volatile.Read(ref MaxActive);
                    if (Current <= Seen || Interlocked.CompareExchange(ref MaxActive, Current, Seen) == Seen)
                        break;
                }
                Thread.Sleep(25);
                Interlocked.Decrement(ref Active);
                var Diagnostics = new List<Diagnostic>();
                if (IncludeDiagnostics)
                {
                    Diagnostics.Add(new Diagnostic(DiagnosticSeverity.Error, "AHT2001",
                        new SourceLocation(Request.Header, 5, 1), "second"));
                    Diagnostics.Add(new Diagnostic(DiagnosticSeverity.Error, "AHT2001",
                        new SourceLocation(Request.Header, 2, 1), "first"));
                }
                var Command = new FCommand("cat", Request.Header, "Fn", "", ImmutableArray.Create("Value"),
                    Request.Header + ":1", false, ImmutableArray<string?>.Empty, ImmutableArray<string>.Empty,
                    "int", ImmutableArray<FParameter>.Empty,
                    new FResult("int", FValueKind.Integer, ImmutableArray<string>.Empty, false));
                return new HeaderScanResult(Request.Header, [Command], [], [], [], [], [], [], Diagnostics);
            }
        }

        private static GenerationRequest Request(params string[] Headers) =>
            new("Test", Environment.CurrentDirectory,
                Headers.Select(Header => new HeaderInput(Header, null)).ToArray(), null, null);

        [TestMethod]
        public void ScansInParallelAndMergesInInputOrder()
        {
            var Scanner = new FakeScanner();
            var Pipeline = new GenerationPipeline(Scanner);

            var Result = Pipeline.Run(Request("C.h", "A.h", "B.h"));

            CollectionAssert.AreEqual(new[] { "C.h", "A.h", "B.h" },
                Result.Commands.Select(Command => Command.Name).ToArray());
            Assert.AreEqual(3, Result.Timing.Headers);
            Assert.AreEqual(3, Result.Timing.HeaderTimes.Count);
            Assert.IsTrue(Result.Timing.Scan > TimeSpan.Zero);
            if (Environment.ProcessorCount > 1)
                Assert.IsTrue(Scanner.MaxActive > 1, "expected concurrent header scans");
        }

        [TestMethod]
        public void SortsMergedDiagnosticsDeterministically()
        {
            var Scanner = new FakeScanner { IncludeDiagnostics = true };
            var Pipeline = new GenerationPipeline(Scanner);

            var Result = Pipeline.Run(Request("B.h", "A.h"));

            CollectionAssert.AreEqual(new[] { "first", "second", "first", "second" },
                Result.Diagnostics.Select(Diagnostic => Diagnostic.Message).ToArray());
            CollectionAssert.AreEqual(new[] { "A.h", "A.h", "B.h", "B.h" },
                Result.Diagnostics.Select(Diagnostic => Diagnostic.Location!.Value.File).ToArray());
        }

        [TestMethod]
        public void DoesNotEmitOutputsWhenDiagnosticsContainErrors()
        {
            var Scanner = new FakeScanner { IncludeDiagnostics = true };
            var Pipeline = new GenerationPipeline(Scanner);

            var Result = Pipeline.Run(new GenerationRequest("Test", Environment.CurrentDirectory,
                [new HeaderInput("A.h", null)], "out.cpp", null));

            Assert.IsTrue(Result.Diagnostics.Any(Diagnostic => Diagnostic.Severity == DiagnosticSeverity.Error));
            Assert.AreEqual(0, Result.Outputs.Count);
        }
    }
}
