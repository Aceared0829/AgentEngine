using System.Collections.Immutable;
using AgentEngine.ReflectionCodeGen;
using Microsoft.VisualStudio.TestTools.UnitTesting;

namespace ReflectionCodeGen.Tests
{
    [TestClass]
    public sealed class MetadataTests
    {
        private static FSType IntType => new(FTSTypeKind.Integer, "int", "int", "number", false, false, false, 32);

        private static FSTypeScriptModule FunctionModule(FSType ReturnType, params FSTSParameter[] Parameters)
        {
            var Function = new FSTSFunction("Down::Use", "Use", "Use", "signature", ReturnType,
                Parameters.ToImmutableArray(), 0, ImmutableArray<string>.Empty, false, null, "", "Down.h:1");
            return new FSTypeScriptModule(ImmutableArray<FSTSType>.Empty, ImmutableArray.Create(Function),
                ImmutableArray<FSTSStaticValue>.Empty);
        }

        [TestMethod]
        public void MetadataIsDeterministicAndLoadableWithImportMapping()
        {
            var Class = new FSTSType("Test::Item", "Item", "Test.Item", "Class", false, "", "Test.h:1",
                ImmutableArray<FSTSProperty>.Empty, ImmutableArray<FSTSMethod>.Empty,
                ImmutableArray<FSTSConstructor>.Empty, ImmutableArray<FSTSStaticValue>.Empty,
                ImmutableArray<(string Name, string Value)>.Empty)
            {
                HasVirtualDestructor = true,
            };
            var Interface = new FSTSType("Test::IWorker", "Worker", "Test.Worker", "Class", true, "", "Test.h:2",
                ImmutableArray<FSTSProperty>.Empty, ImmutableArray<FSTSMethod>.Empty,
                ImmutableArray<FSTSConstructor>.Empty, ImmutableArray<FSTSStaticValue>.Empty,
                ImmutableArray<(string Name, string Value)>.Empty)
            {
                IsInterface = true,
                HasVirtualDestructor = true,
            };
            var Delegate = new FDelegateModel("Test::FOnX", "FOnX", "Test.FOnX",
                "AgentEngine::TDelegate<int(int)>", "Test::FOnX", false, false, IntType,
                ImmutableArray.Create(new FSTSParameter("arg0", IntType, false)), "", "Test.h:3");
            var Module = new FSTypeScriptModule(ImmutableArray.Create(Class, Interface),
                ImmutableArray<FSTSFunction>.Empty, ImmutableArray<FSTSStaticValue>.Empty)
            {
                Delegates = ImmutableArray.Create(Delegate),
            };
            var Resolved = TypeScriptModuleResolver.Resolve(Module);

            string First = ReflectionMetaEmitter.Emit("Upstream", Resolved);
            string Second = ReflectionMetaEmitter.Emit("Upstream", Resolved);
            Assert.AreEqual(First, Second);
            StringAssert.Contains(First, "\"module\": \"Upstream\"");
            StringAssert.Contains(First, "\"tsPath\": \"Test.Item\"");
            StringAssert.Contains(First, "\"readOnlyTsPath\": \"Test.ReadOnlyItem\"");
            StringAssert.Contains(First, "\"kind\": \"Interface\"");
            StringAssert.Contains(First, "\"tsPath\": \"Test.FOnX\"");
            StringAssert.Contains(First, "\"functionLiteralTsType\": \"Test.FOnX | ((arg0: number) => number)\"");

            string Temp = Path.GetTempFileName();
            try
            {
                File.WriteAllText(Temp, First);
                var External = FExternalMetadata.Load([Temp],
                    new Dictionary<string, string>(StringComparer.Ordinal) { ["Upstream"] = "./Upstream.mjs" });
                var Type = External.FindType("Test::Item");
                Assert.IsNotNull(Type);
                Assert.AreEqual("./Upstream.mjs", Type.ImportSpecifier);
                Assert.AreEqual("Test.ReadOnlyItem", Type.ReadOnlyTSPath);
                var FoundDelegate = External.FindDelegate("FOnX", "AgentEngine::TDelegate<int(int)>", "AgentEngine::TDelegate<int(int)>");
                Assert.IsNotNull(FoundDelegate);
                Assert.AreEqual("./Upstream.mjs", FoundDelegate.ImportSpecifier);
            }
            finally
            {
                File.Delete(Temp);
            }
        }

        [TestMethod]
        public void ExternalReferencesGenerateImportsWithoutUpstreamDefinitions()
        {
            var ExternalClass = new FSType(FTSTypeKind.Class, "Test::Item*", "Test::Item", "Test.Item | null",
                false, true, false, 0, "Test::Item", External: true, ImportSpecifier: "./Upstream.mjs");
            var ExternalDelegate = new FSType(FTSTypeKind.Delegate, "Test::FOnX", "Test::FOnX",
                "Test.FOnX | ((arg0: number) => number)", false, false, false, 0, "Test::FOnX",
                External: true, ImportSpecifier: "./Upstream.mjs");
            var Module = FunctionModule(ExternalClass,
                new FSTSParameter("Input", ExternalClass, false),
                new FSTSParameter("Callback", ExternalDelegate, false));
            var Resolved = TypeScriptModuleResolver.Resolve(Module);

            var Declaration = TsDeclarationEmitter.Emit(Resolved, Resolved.Functions);
            StringAssert.Contains(Declaration.Declaration,
                "import type { Test } from \"./Upstream.mjs\";");
            StringAssert.Contains(Declaration.Declaration,
                "export function Use(Input: Test.Item | null, Callback: Test.FOnX | ((arg0: number) => number)): Test.Item | null;");
            Assert.IsFalse(Declaration.Declaration.Contains("export class Item", StringComparison.Ordinal));

            var Diagnostics = new DiagnosticBag();
            TypeScriptValidator.Validate(Resolved, Diagnostics);
            Assert.IsFalse(Diagnostics.Items.Any(Item => Item.Code == DiagnosticCodes.MissingTypeScriptType));
        }
    }
}
