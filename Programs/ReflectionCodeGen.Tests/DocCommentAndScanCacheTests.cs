using AgentEngine.ReflectionCodeGen;
using Microsoft.VisualStudio.TestTools.UnitTesting;

namespace ReflectionCodeGen.Tests
{
    [TestClass]
    public sealed class DocCommentAndScanCacheTests
    {
        [TestMethod]
        public void ParseStopsBeforeParamAndDetailedDoesNotAppendIt()
        {
            string Prefix = "    /**\n     * Imports an asset.\n     * @param Asset input\n     */\n    ";

            var Detailed = DocCommentParser.ParseDetailed(Prefix);

            Assert.AreEqual("Imports an asset.", DocCommentParser.Parse(Prefix));
            Assert.AreEqual("Imports an asset.", Detailed.Description);
            Assert.IsFalse(Detailed.Description.Contains("@param", StringComparison.OrdinalIgnoreCase));
            Assert.AreEqual(1, Detailed.Parameters.Count);
            Assert.AreEqual("Asset", Detailed.Parameters[0].Name);
            Assert.AreEqual("input", Detailed.Parameters[0].Description);
        }

        [TestMethod]
        public void ParseKeepsExistingLineDocumentation()
        {
            string Prefix = "    /// First line\n    /// Second line\n    ";

            var Detailed = DocCommentParser.ParseDetailed(Prefix);

            Assert.AreEqual("First line\nSecond line", DocCommentParser.Parse(Prefix));
            Assert.AreEqual("First line\nSecond line", Detailed.Description);
            Assert.AreEqual(0, Detailed.Parameters.Count);
        }

        [TestMethod]
        public void ParseDropsDocumentationWhenCodeBreaksAdjacency()
        {
            string Prefix = "    /// Detached\n    int Value;\n    ";

            var Detailed = DocCommentParser.ParseDetailed(Prefix);

            Assert.AreEqual("", DocCommentParser.Parse(Prefix));
            Assert.AreEqual("", Detailed.Description);
            Assert.AreEqual(0, Detailed.Parameters.Count);
        }

        [TestMethod]
        public void ParseDetailedKeepsContinuationBlankLinesAndStopsAtNextTag()
        {
            string Prefix =
                "/**\n" +
                " * Imports an asset.\n" +
                " *\n" +
                " * Second paragraph.\n" +
                " * @param Asset input line\n" +
                " *     continued\n" +
                " *\n" +
                " *     after blank\n" +
                " * @return ignored\n" +
                " * not a param\n" +
                " * @param To destination\n" +
                " * @param\n" +
                " * orphan\n" +
                " * @Param Case kept\n" +
                " */\n" +
                "    ";

            var Detailed = DocCommentParser.ParseDetailed(Prefix);

            Assert.AreEqual("Imports an asset.\n\nSecond paragraph.", DocCommentParser.Parse(Prefix));
            Assert.AreEqual(DocCommentParser.Parse(Prefix), Detailed.Description);
            Assert.AreEqual(3, Detailed.Parameters.Count);
            Assert.AreEqual("Asset", Detailed.Parameters[0].Name);
            Assert.AreEqual("input line\n    continued\n\n    after blank", Detailed.Parameters[0].Description);
            Assert.AreEqual("To", Detailed.Parameters[1].Name);
            Assert.AreEqual("destination", Detailed.Parameters[1].Description);
            Assert.AreEqual("Case", Detailed.Parameters[2].Name);
            Assert.AreEqual("kept", Detailed.Parameters[2].Description);
        }

        [TestMethod]
        public void ParseDetailedTrimsParamEdgesLikeFunctionDescription()
        {
            string Block =
                "/**\n" +
                " * Summary.\n" +
                " *\n" +
                " * @param Asset\n" +
                " *\n" +
                " *     continued only\n" +
                " *\n" +
                " */\n";
            string Lines =
                "/// First line\n" +
                "/// Second line\n" +
                "///\n" +
                "/// @param Asset input\n" +
                "///     continued\n" +
                "///\n" +
                "/// @param To dest\n";

            var BlockDetailed = DocCommentParser.ParseDetailed(Block);
            var LineDetailed = DocCommentParser.ParseDetailed(Lines);

            Assert.AreEqual("Summary.", DocCommentParser.Parse(Block));
            Assert.AreEqual("Summary.", BlockDetailed.Description);
            Assert.AreEqual("continued only", BlockDetailed.Parameters[0].Description);
            Assert.AreEqual("First line\nSecond line", DocCommentParser.Parse(Lines));
            Assert.AreEqual("First line\nSecond line", LineDetailed.Description);
            Assert.AreEqual("input\n    continued", LineDetailed.Parameters[0].Description);
            Assert.AreEqual("dest", LineDetailed.Parameters[1].Description);
        }

        [TestMethod]
        public void ParseDetailedUsesTheSameAdjacencyAsParse()
        {
            string Separated =
                "/// Old summary\n" +
                "/// @param Asset old\n" +
                "\n" +
                "/// New summary\n";
            string Broken =
                "/// Imports an asset.\n" +
                "/// @param Asset input\n" +
                "int Value;\n" +
                "/// Detached\n";

            var SeparatedDetailed = DocCommentParser.ParseDetailed(Separated);
            var BrokenDetailed = DocCommentParser.ParseDetailed(Broken);

            Assert.AreEqual("New summary", DocCommentParser.Parse(Separated));
            Assert.AreEqual("New summary", SeparatedDetailed.Description);
            Assert.AreEqual(0, SeparatedDetailed.Parameters.Count);
            Assert.AreEqual("Detached", DocCommentParser.Parse(Broken));
            Assert.AreEqual("Detached", BrokenDetailed.Description);
            Assert.AreEqual(0, BrokenDetailed.Parameters.Count);
        }

        [TestMethod]
        public void ParseDetailedAcceptsDoxygenDirectionQualifiers()
        {
            string Prefix =
                "/**\n" +
                " * Summary.\n" +
                " * @param[in] Asset input\n" +
                " * @param[out] Result output\n" +
                " * @param[in,out] State mutable\n" +
                " */\n" +
                "    ";

            var Detailed = DocCommentParser.ParseDetailed(Prefix);

            Assert.AreEqual("Summary.", Detailed.Description);
            Assert.AreEqual(3, Detailed.Parameters.Count);
            Assert.AreEqual("Asset", Detailed.Parameters[0].Name);
            Assert.AreEqual("input", Detailed.Parameters[0].Description);
            Assert.AreEqual("Result", Detailed.Parameters[1].Name);
            Assert.AreEqual("output", Detailed.Parameters[1].Description);
            Assert.AreEqual("State", Detailed.Parameters[2].Name);
            Assert.AreEqual("mutable", Detailed.Parameters[2].Description);
        }

        [TestMethod]
        public void ParseDetailedTrimsCarriageReturnsFromCrLfComments()
        {
            string Prefix = "/// First line\r\n/// @param Asset input\r\n";

            var Detailed = DocCommentParser.ParseDetailed(Prefix);

            Assert.AreEqual("First line", Detailed.Description);
            Assert.AreEqual(1, Detailed.Parameters.Count);
            Assert.AreEqual("input", Detailed.Parameters[0].Description);
            Assert.IsFalse(Detailed.Description.Contains('\r'));
        }

        [TestMethod]
        public void CacheRoundTripsStructuredCliShapes()
        {
            string Root = Path.Combine(Path.GetTempPath(), "agentengine-cache-shape-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(Root);
            try
            {
                string Header = Path.Combine(Root, "Header.h");
                string CacheDirectory = Path.Combine(Root, "cache");
                File.WriteAllText(Header, "header");
                var Shape = new FCliShape(FCliNodeKind.Variant, "std::variant<int,std::string>",
                    Alternatives:
                    [
                        new FCliShape(FCliNodeKind.Integer, "int"),
                        new FCliShape(FCliNodeKind.String, "std::string"),
                    ]);
                var Parameter = new FParameter("Value", "std::variant<int,std::string>", null,
                    FValueKind.Structured, [], Shape: Shape);
                var Command = new FCommand("demo", "echo", "Demo::Echo", "", ["Value"], "Header.h:1", false,
                    [null], ["std::variant<int,std::string>"], "std::string", [Parameter],
                    new FResult("std::string", FValueKind.String, [], false));
                var Scanner = new StructuredScanner(Command);
                var Cache = new HeaderScanCache(CacheDirectory, "-std=c++23");
                var Request = new HeaderScanRequest(Header, null);

                var First = Cache.Scan(Scanner, Request);
                var Second = Cache.Scan(Scanner, Request);

                Assert.AreEqual(1, Scanner.Calls, "structured CLI command must round-trip through the cache");
                var CachedShape = Second.Commands.Single().ParameterInfo.Single().Shape;
                Assert.IsNotNull(CachedShape);
                Assert.AreEqual(FCliNodeKind.Variant, CachedShape.Kind);
                Assert.AreEqual(2, CachedShape.Alternatives?.Length ?? 0);
                Assert.AreEqual("int", CachedShape.Alternatives!.Value[0].NativeType);
                Assert.AreEqual("std::string", CachedShape.Alternatives.Value[1].NativeType);
                Assert.AreEqual(First.Commands.Single().Function, Second.Commands.Single().Function);
            }
            finally
            {
                Directory.Delete(Root, true);
            }
        }

        [TestMethod]
        public void CacheStoreLeavesNoTemporaryBesideFinalEntry()
        {
            string Root = Path.Combine(Path.GetTempPath(), "agentengine-cache-atomic-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(Root);
            try
            {
                string Header = Path.Combine(Root, "Header.h");
                string CacheDirectory = Path.Combine(Root, "cache");
                File.WriteAllText(Header, "header-v1");
                var Scanner = new CountingScanner();
                var Cache = new HeaderScanCache(CacheDirectory, "-std=c++23");
                var Request = new HeaderScanRequest(Header, null);

                var First = Cache.Scan(Scanner, Request);

                Assert.AreEqual(1, Scanner.Calls);
                Assert.AreSame(Scanner.Last, First);
                string CacheFile = Directory.GetFiles(CacheDirectory, "*.json").Single();
                Assert.IsFalse(Path.GetFileName(CacheFile).Contains(".tmp-", StringComparison.Ordinal));
                StringAssert.Contains(File.ReadAllText(CacheFile), "\"Version\":4");
                AssertNoTemporaryFiles(CacheDirectory);

                var Second = Cache.Scan(Scanner, Request);

                Assert.AreEqual(1, Scanner.Calls, "unchanged header must hit the cache");
                Assert.AreEqual(First.Header, Second.Header);
                AssertNoTemporaryFiles(CacheDirectory);
            }
            finally
            {
                Directory.Delete(Root, true);
            }
        }

        [TestMethod]
        public void FailedCacheStoreDeletesTemporaryAndReturnsScanResult()
        {
            string Root = Path.Combine(Path.GetTempPath(), "agentengine-cache-fail-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(Root);
            try
            {
                string Header = Path.Combine(Root, "Header.h");
                string CacheDirectory = Path.Combine(Root, "cache");
                File.WriteAllText(Header, "header-v1");
                var Scanner = new CountingScanner();
                var Cache = new HeaderScanCache(CacheDirectory, "-std=c++23");
                var Request = new HeaderScanRequest(Header, null);
                Cache.Scan(Scanner, Request);
                string CacheFile = Directory.GetFiles(CacheDirectory, "*.json").Single();
                File.Delete(CacheFile);
                Directory.CreateDirectory(CacheFile);

                var Returned = Cache.Scan(Scanner, Request);

                Assert.AreEqual(2, Scanner.Calls, "unreadable cache entry must scan again");
                Assert.AreSame(Scanner.Last, Returned);
                Assert.IsTrue(Directory.Exists(CacheFile), "move onto a directory must fail");
                Assert.AreEqual(0, Directory.GetFiles(CacheDirectory, "*.json").Length);
                AssertNoTemporaryFiles(CacheDirectory);
            }
            finally
            {
                Directory.Delete(Root, true);
            }
        }

        private static void AssertNoTemporaryFiles(string DirectoryPath)
        {
            string[] Temporary = Directory.GetFiles(DirectoryPath, "*.tmp-*");
            Assert.AreEqual(0, Temporary.Length, string.Join(", ", Temporary));
        }

        private sealed class CountingScanner : IHeaderScanner
        {
            public int Calls;
            public HeaderScanResult? Last;

            public HeaderScanResult Scan(HeaderScanRequest Request)
            {
                Calls++;
                Last = new HeaderScanResult(Request.Header, [], [], [], [], [], [], [], []);
                return Last;
            }
        }

        private sealed class StructuredScanner : IHeaderScanner
        {
            private readonly FCommand Command;
            public int Calls;

            public StructuredScanner(FCommand Command) => this.Command = Command;

            public HeaderScanResult Scan(HeaderScanRequest Request)
            {
                Calls++;
                return new HeaderScanResult(Request.Header, [Command], [], [], [], [], [], [], []);
            }
        }
    }
}
