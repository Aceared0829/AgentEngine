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
            public Func<HeaderScanRequest, HeaderScanResult>? Build;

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
                if (Build != null)
                    return Build(Request);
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

        private static HeaderScanResult RichResult(string Header)
        {
            var IntType = new FSType(FTSTypeKind.Integer, "int", "int", "number", false, false, false, 32);
            var VoidType = new FSType(FTSTypeKind.Void, "void", "void", "void", false, false, false, 0);
            var Command = new FCommand("cat", "run", "Test::Host::Run", "Runs", ImmutableArray.Create("Value"),
                "Test.h:3", false, ImmutableArray<string?>.Empty.Add(null), ImmutableArray.Create("int"), "int",
                ImmutableArray.Create(new FParameter("Value", "int", null, FValueKind.Integer,
                    ImmutableArray<string>.Empty)),
                new FResult("int", FValueKind.Integer, ImmutableArray<string>.Empty, false),
                "CallCLI0", "Test::Host", false, "std::type_identity_t<int> (*)(int)");
            var HostReflected = new FReflectedType("Test::Host", "Class", 0, ImmutableArray<string>.Empty,
                ImmutableArray.Create(new FReflectedProperty("Value", "int", false, "value")),
                ImmutableArray<FMethod>.Empty, ImmutableArray<FConstructor>.Empty,
                ImmutableArray<FEnumValue>.Empty, "Test.h:1");
            var ModeReflected = new FReflectedType("Test::Mode", "Enum", 0, ImmutableArray<string>.Empty,
                ImmutableArray<FReflectedProperty>.Empty, ImmutableArray<FMethod>.Empty,
                ImmutableArray<FConstructor>.Empty,
                ImmutableArray.Create(new FEnumValue("Fast", "0"), new FEnumValue("Slow", "1")), "Test.h:2");
            var HostProperty = new FSTSProperty("Value", "Value", "Test.Host.Value", "Test::Host::Value",
                IntType, false, false, "value", "Test.h:1");
            var Host = new FSTSType("Test::Host", "Host", "Test.Host", "Class", false, "", "Test.h:1",
                ImmutableArray.Create(HostProperty), ImmutableArray<FSTSMethod>.Empty,
                ImmutableArray<FSTSConstructor>.Empty, ImmutableArray<FSTSStaticValue>.Empty,
                ImmutableArray<FEnumValue>.Empty);
            var Mode = new FSTSType("Test::Mode", "Mode", "Test.Mode", "Enum", false, "", "Test.h:2",
                ImmutableArray<FSTSProperty>.Empty, ImmutableArray<FSTSMethod>.Empty,
                ImmutableArray<FSTSConstructor>.Empty, ImmutableArray<FSTSStaticValue>.Empty,
                ImmutableArray.Create(new FEnumValue("Fast", "0"), new FEnumValue("Slow", "1")));
            var Run = new FSTSMethod("Run", "Run", "Test.Contract.Run", "Test::Contract::Run", "void ()",
                VoidType, ImmutableArray<FSTSParameter>.Empty, 0, ImmutableArray<string>.Empty, false, true,
                "", "Test.h:3", PureVirtual: true)
            {
                IsVirtual = true,
            };
            var Constructor = new FSTSConstructor("Contract()", ImmutableArray<FSTSParameter>.Empty, 0,
                "Test.h:3", ImmutableArray<string>.Empty, true)
            {
                Access = AccessKind.Protected,
            };
            var Contract = new FSTSType("Test::Contract", "Contract", "Test.Contract", "Class", true, "",
                "Test.h:3", ImmutableArray<FSTSProperty>.Empty, ImmutableArray.Create(Run),
                ImmutableArray.Create(Constructor), ImmutableArray<FSTSStaticValue>.Empty,
                ImmutableArray<FEnumValue>.Empty)
            {
                IsInterface = true,
                HasVirtualDestructor = true,
                PureVirtuals = ImmutableArray.Create(new FSTSPureVirtual(FSTSSignatureKey.MethodKey(Run), "Run")),
            };
            return new HeaderScanResult(Header, [Command], [HostReflected, ModeReflected],
                [Host, Mode, Contract], [], [], [], [], []);
        }

        [TestMethod]
        public void WarmCachePreservesModelsAndEmitsIdenticalCliCppAndTypeScript()
        {
            string Root = Path.Combine(Path.GetTempPath(), "agentengine-warm-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(Root);
            try
            {
                string Header = Path.Combine(Root, "Header.h");
                string CacheDirectory = Path.Combine(Root, "cache");
                File.WriteAllText(Header, "header");
                var Scanner = new FakeScanner { Build = Request => RichResult(Request.Header) };
                var Pipeline = new GenerationPipeline(Scanner);
                var Request = new GenerationRequest("Probe", Root, [new HeaderInput(Header, null)],
                    Path.Combine(Root, "out", "Probe.reflection.generated.cpp"), Path.Combine(Root, "ts"),
                    CacheDirectory, "-std=c++23");

                var First = Pipeline.Run(Request);
                Assert.AreEqual(1, Scanner.Calls);
                Assert.IsFalse(First.Diagnostics.Any(Diagnostic => Diagnostic.Severity == DiagnosticSeverity.Error));
                Assert.IsTrue(First.Outputs.Count > 0);

                var Second = Pipeline.Run(Request);
                Assert.AreEqual(1, Scanner.Calls, "second run must hit the warm cache");
                CollectionAssert.AreEquivalent(First.Outputs.Keys.ToArray(), Second.Outputs.Keys.ToArray());
                foreach (var (Path, Contents) in First.Outputs)
                    Assert.AreEqual(Contents, Second.Outputs[Path], $"output changed after cache hit: {Path}");

                var Command = Second.Commands.Single();
                CollectionAssert.AreEqual(new[] { "int" }, Command.NativeParameters.ToArray());
                Assert.AreEqual("int", Command.ReturnType);
                Assert.AreEqual("CallCLI0", Command.HelperName);
                Assert.AreEqual("Test::Host", Command.OwnerType);
                Assert.AreEqual("std::type_identity_t<int> (*)(int)", Command.PointerType);
                Assert.AreEqual("Value", Command.ParameterInfo.Single().Name);
                Assert.AreEqual("int", Command.ResultInfo.NativeType);
                Assert.AreEqual("Value", Second.Types.Single(Type => Type.Name == "Test::Host").Properties.Single().Name);
                CollectionAssert.AreEqual(new[] { "Fast", "Slow" },
                    Second.Types.Single(Type => Type.Name == "Test::Mode").Values.Select(Value => Value.Name).ToArray());
                var Interface = Second.TypeScript.Types.Single(Type => Type.NativeName == "Test::Contract");
                Assert.AreEqual("Run", Interface.PureVirtuals.Single().Name);
                CollectionAssert.AreEqual(new[] { "Fast", "Slow" },
                    Second.TypeScript.Types.Single(Type => Type.NativeName == "Test::Mode")
                        .EnumValues.Select(Value => Value.Name).ToArray());

                string Cpp = Second.Outputs[Path.Combine(Root, "out", "Probe.reflection.generated.cpp")];
                StringAssert.Contains(Cpp, "\"cat\", \"run\"");
                StringAssert.Contains(Cpp, "CallCLI0");
                StringAssert.Contains(Cpp, "BindProperty<::Test::Host, &::Test::Host::Value");
                StringAssert.Contains(Cpp, "BindEnumEntry(\"Fast\", ::Test::Mode::Fast)");
                String Dts = Second.Outputs[Path.Combine(Root, "ts", "Probe.d.ts")];
                StringAssert.Contains(Dts, "readonly Fast: \"Fast\";");
                StringAssert.Contains(Dts, "Value: number;");
                StringAssert.Contains(Dts, "export abstract class Contract");
                StringAssert.Contains(Dts, "abstract Run(): void;");

                string CacheText = string.Join("\n", Directory.GetFiles(CacheDirectory, "*.json").Select(File.ReadAllText));
                StringAssert.Contains(CacheText, "\"NativeParameters\"");
                StringAssert.Contains(CacheText, "\"PureVirtuals\"");
                StringAssert.Contains(CacheText, "\"EnumValues\"");
                StringAssert.Contains(CacheText, "\"Properties\"");
            }
            finally
            {
                Directory.Delete(Root, true);
            }
        }

        [TestMethod]
        public void CacheUsesOverlayFingerprintAndIgnoresBodyTargetDiskContent()
        {
            string Root = Path.Combine(Path.GetTempPath(), "agentengine-overlay-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(Root);
            try
            {
                string Header = Path.Combine(Root, "Header.h");
                string Body = Path.Combine(Root, "Header.generated.h");
                string CacheDirectory = Path.Combine(Root, "cache");
                File.WriteAllText(Header, "header");
                File.WriteAllText(Body, "old-generated");
                var Scanner = new FakeScanner { Dependency = Body, Probe = Body };
                var Pipeline = new GenerationPipeline(Scanner);
                var Request = new GenerationRequest("Test", Root, [new HeaderInput(Header, Body)], null, null,
                    CacheDirectory, "-std=c++23", "overlay-v1");

                Pipeline.Run(Request);
                Assert.AreEqual(1, Scanner.Calls);
                File.WriteAllText(Body, "new-generated");
                Pipeline.Run(Request);
                Assert.AreEqual(1, Scanner.Calls, "old .generated.h disk content must not invalidate the cache");

                Pipeline.Run(Request with { OverlayFingerprint = "overlay-v2" });
                Assert.AreEqual(2, Scanner.Calls, "changed overlay fingerprint must invalidate the cache");
                File.WriteAllText(Body, "newer-generated");
                Pipeline.Run(Request with { OverlayFingerprint = "overlay-v2" });
                Assert.AreEqual(2, Scanner.Calls);
            }
            finally
            {
                Directory.Delete(Root, true);
            }
        }
    }
}
