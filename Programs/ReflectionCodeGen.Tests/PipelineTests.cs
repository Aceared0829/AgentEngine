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
            public int Calls;
            public string? Dependency;
            public string? Probe;

            public HeaderScanResult Scan(HeaderScanRequest Request)
            {
                Interlocked.Increment(ref Calls);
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
                return new HeaderScanResult(Request.Header, [Command], [], [], [], [], [],
                    Dependency == null ? [] : [Dependency], Diagnostics,
                    Probe == null ? null : [Probe]);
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

        [TestMethod]
        public void CachesScansUntilProbeAppearsAndDoesNotCacheErrors()
        {
            string Root = Path.Combine(Path.GetTempPath(), "agentengine-probe-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(Root);
            try
            {
                string Header = Path.Combine(Root, "Header.h");
                string Probe = Path.Combine(Root, "Optional.h");
                string CacheDirectory = Path.Combine(Root, "cache");
                File.WriteAllText(Header, "header");
                var Scanner = new FakeScanner { Probe = Probe };
                var Pipeline = new GenerationPipeline(Scanner);
                var Request = new GenerationRequest("Test", Root, [new HeaderInput(Header, null)], null, null,
                    CacheDirectory, "-std=c++23");

                Pipeline.Run(Request);
                Assert.AreEqual(1, Scanner.Calls);
                Pipeline.Run(Request);
                Assert.AreEqual(1, Scanner.Calls, "missing probe must still hit the cache");

                File.WriteAllText(Probe, "new header");
                Pipeline.Run(Request);
                Assert.AreEqual(2, Scanner.Calls, "new probe file must invalidate the cache");

                string ErrorHeader = Path.Combine(Root, "Error.h");
                File.WriteAllText(ErrorHeader, "error");
                var ErrorScanner = new FakeScanner { IncludeDiagnostics = true };
                var ErrorPipeline = new GenerationPipeline(ErrorScanner);
                var ErrorRequest = new GenerationRequest("Test", Root, [new HeaderInput(ErrorHeader, null)], null,
                    null, CacheDirectory, "-std=c++23");
                ErrorPipeline.Run(ErrorRequest);
                ErrorPipeline.Run(ErrorRequest);
                Assert.AreEqual(2, ErrorScanner.Calls, "diagnostic failures must not be cached");
            }
            finally
            {
                Directory.Delete(Root, true);
            }
        }

        [TestMethod]
        public void CachesScansUntilHeaderDependencyOrCompilerFingerprintChanges()
        {
            string Root = Path.Combine(Path.GetTempPath(), "agentengine-pipeline-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(Root);
            try
            {
                string Header = Path.Combine(Root, "Header.h");
                string Dependency = Path.Combine(Root, "Dep.h");
                string CacheDirectory = Path.Combine(Root, "cache");
                File.WriteAllText(Header, "header-v1");
                File.WriteAllText(Dependency, "dep-v1");

                var Scanner = new FakeScanner { Dependency = Dependency };
                var Pipeline = new GenerationPipeline(Scanner);
                var Request = new GenerationRequest("Test", Root, [new HeaderInput(Header, null)], null, null,
                    CacheDirectory, "-std=c++23");

                Pipeline.Run(Request);
                Assert.AreEqual(1, Scanner.Calls);
                Pipeline.Run(Request);
                Assert.AreEqual(1, Scanner.Calls, "unchanged header and dependency must hit the cache");

                File.WriteAllText(Dependency, "dep-v2");
                Pipeline.Run(Request);
                Assert.AreEqual(2, Scanner.Calls, "changed dependency must invalidate the cache");

                File.WriteAllText(Header, "header-v2");
                Pipeline.Run(Request);
                Assert.AreEqual(3, Scanner.Calls, "changed entry header must invalidate the cache");

                Pipeline.Run(Request with { CompilerFingerprint = "-std=c++20" });
                Assert.AreEqual(4, Scanner.Calls, "changed compiler flags must invalidate the cache");
            }
            finally
            {
                Directory.Delete(Root, true);
            }
        }
    }
}
