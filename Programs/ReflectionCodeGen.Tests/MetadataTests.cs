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
                ImmutableArray<FEnumValue>.Empty)
            {
                HasVirtualDestructor = true,
            };
            var Interface = new FSTSType("Test::IWorker", "Worker", "Test.Worker", "Class", true, "", "Test.h:2",
                ImmutableArray<FSTSProperty>.Empty, ImmutableArray<FSTSMethod>.Empty,
                ImmutableArray<FSTSConstructor>.Empty, ImmutableArray<FSTSStaticValue>.Empty,
                ImmutableArray<FEnumValue>.Empty)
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
            StringAssert.Contains(First, "\"functionLiteralTsType\": \"Upstream.Test.FOnX | ((arg0: number) => number)\"");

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
                Assert.AreEqual("Upstream.Test.FOnX | ((arg0: number) => number)", FoundDelegate.FunctionLiteralTsType);
            }
            finally
            {
                File.Delete(Temp);
            }
        }

        [TestMethod]
        public void MetadataFunctionLiteralKeepsModuleQualifiedLocalAndTransitiveTypes()
        {
            var Mode = new FSTSType("Test::Mode", "Mode", "Test.Mode", "Enum", false, "", "Test.h:1",
                ImmutableArray<FSTSProperty>.Empty, ImmutableArray<FSTSMethod>.Empty,
                ImmutableArray<FSTSConstructor>.Empty, ImmutableArray<FSTSStaticValue>.Empty,
                ImmutableArray.Create(new FEnumValue("Fast", "0")));
            var ModeType = new FSType(FTSTypeKind.Enum, "Test::Mode", "Test::Mode", "Mode",
                false, false, false, 0, "Test::Mode");
            var LocalDelegate = new FDelegateModel("Test::FOnLocal", "FOnLocal", "Test.FOnLocal",
                "AgentEngine::TDelegate<int(Test::Mode)>", "Test::FOnLocal", false, false, IntType,
                ImmutableArray.Create(new FSTSParameter("arg0", ModeType, false)), "", "Test.h:2");
            var UpstreamMode = new FSType(FTSTypeKind.Enum, "Up::Mode", "Up::Mode", "UpMod.Test.Mode",
                false, false, false, 0, "Up::Mode", External: true, ImportSpecifier: "./Up.mjs",
                ExternalModule: "UpMod", ExternalImports: [new FExternalImport("UpMod", "./Up.mjs")]);
            var TransitiveDelegate = new FDelegateModel("Test::FOnRemote", "FOnRemote", "Test.FOnRemote",
                "AgentEngine::TDelegate<int(Up::Mode)>", "Test::FOnRemote", false, false, IntType,
                ImmutableArray.Create(new FSTSParameter("arg0", UpstreamMode, false)), "", "Test.h:3");
            var Module = new FSTypeScriptModule(ImmutableArray.Create(Mode),
                ImmutableArray<FSTSFunction>.Empty, ImmutableArray<FSTSStaticValue>.Empty)
            {
                Delegates = ImmutableArray.Create(LocalDelegate, TransitiveDelegate),
            };

            string Text = ReflectionMetaEmitter.Emit("DownMod", Module);

            StringAssert.Contains(Text,
                "\"functionLiteralTsType\": \"DownMod.Test.FOnLocal | ((arg0: DownMod.Test.Mode) => number)\"");
            StringAssert.Contains(Text,
                "\"functionLiteralTsType\": \"DownMod.Test.FOnRemote | ((arg0: UpMod.Test.Mode) => number)\"");
        }

        [TestMethod]
        public void ExternalDelegateMatchingIsExactAndNamespaceBounded()
        {
            string Temp = Path.GetTempFileName();
            try
            {
                File.WriteAllText(Temp, """
                {
                  "version": 1,
                  "module": "Up",
                  "types": [],
                  "delegates": [
                    {
                      "nativeName": "A::FOnX",
                      "nativeType": "AgentEngine::TDelegate<int(int)>",
                      "name": "FOnX",
                      "tsPath": "A.FOnX",
                      "functionLiteralTsType": "Up.A.FOnX | ((arg0: number) => number)"
                    },
                    {
                      "nativeName": "B::FOnX",
                      "nativeType": "AgentEngine::TDelegate<int(int)>",
                      "name": "FOnX",
                      "tsPath": "B.FOnX",
                      "functionLiteralTsType": "Up.B.FOnX | ((arg0: number) => number)"
                    }
                  ]
                }
                """);
                var External = FExternalMetadata.Load([Temp],
                    new Dictionary<string, string>(StringComparer.Ordinal) { ["Up"] = "./Up.mjs" });

                // 未限定别名在双上游同签名下不猜第一个，必须由限定别名精确选择。
                Assert.IsNull(External.FindDelegate("FOnX", "AgentEngine::TDelegate<int(int)>",
                    "AgentEngine::TDelegate<int(int)>"));
                Assert.AreEqual("A::FOnX", External.FindDelegate("A::FOnX", "A::FOnX",
                    "AgentEngine::TDelegate<int(int)>", "AgentEngine::TDelegate<int(int)>")?.NativeName);
                Assert.AreEqual("B::FOnX", External.FindDelegate("B::FOnX", "Other", "Other", "Other")?.NativeName);
                // 后缀必须位于命名空间边界，不能命中 FOnX 之外的子串。
                Assert.IsNull(External.FindDelegate("OnX", "AgentEngine::TDelegate<void(int)>",
                    "AgentEngine::TDelegate<void(int)>"));
            }
            finally
            {
                File.Delete(Temp);
            }
        }

        [TestMethod]
        public void ExternalReferencesGenerateModuleAliasImportsWithoutUpstreamDefinitions()
        {
            var ExternalClass = new FSType(FTSTypeKind.Class, "Test::Item*", "Test::Item",
                "Upstream.Test.Item | null", false, true, false, 0, "Test::Item",
                External: true, ImportSpecifier: "./Upstream.mjs", ExternalModule: "Upstream",
                ExternalImports: [new FExternalImport("Upstream", "./Upstream.mjs")]);
            var ExternalDelegate = new FSType(FTSTypeKind.Delegate, "Test::FOnX", "Test::FOnX",
                "Upstream.Test.FOnX | ((arg0: number) => number)", false, false, false, 0, "Test::FOnX",
                External: true, ImportSpecifier: "./Upstream.mjs", ExternalModule: "Upstream",
                ExternalImports: [new FExternalImport("Upstream", "./Upstream.mjs")],
                DelegateFunctionType: "(arg0: number) => number");
            var Module = FunctionModule(ExternalClass,
                new FSTSParameter("Input", ExternalClass, false),
                new FSTSParameter("Callback", ExternalDelegate, false));
            var Resolved = TypeScriptModuleResolver.Resolve(Module);

            var Declaration = TsDeclarationEmitter.Emit(Resolved, Resolved.Functions);
            StringAssert.Contains(Declaration.Declaration,
                "import type * as Upstream from \"./Upstream.mjs\";");
            StringAssert.Contains(Declaration.Declaration,
                "export function Use(Input: Upstream.Test.Item | null, Callback: Upstream.Test.FOnX | ((arg0: number) => number)): Upstream.Test.Item | null;");
            Assert.IsFalse(Declaration.Declaration.Contains("import type {", StringComparison.Ordinal));
            Assert.IsFalse(Declaration.Declaration.Contains("export class Item", StringComparison.Ordinal));

            var Diagnostics = new DiagnosticBag();
            TypeScriptValidator.Validate(Resolved, Diagnostics);
            Assert.IsFalse(Diagnostics.Items.Any(Item => Item.Code == DiagnosticCodes.MissingTypeScriptType));
        }

        [TestMethod]
        public void SameRootNamespaceFromTwoModulesUsesDistinctModuleAliases()
        {
            var First = new FSType(FTSTypeKind.Class, "Shared::Item*", "Shared::Item",
                "FirstModule.Shared.Item | null", false, true, false, 0, "Shared::Item",
                External: true, ImportSpecifier: "./First.mjs", ExternalModule: "FirstModule",
                ExternalImports: [new FExternalImport("FirstModule", "./First.mjs")]);
            var Second = new FSType(FTSTypeKind.Class, "Shared::Item*", "Shared::Item",
                "SecondModule.Shared.Item | null", false, true, false, 0, "Shared::Item",
                External: true, ImportSpecifier: "./Second.mjs", ExternalModule: "SecondModule",
                ExternalImports: [new FExternalImport("SecondModule", "./Second.mjs")]);
            var Module = FunctionModule(First,
                new FSTSParameter("Left", First, false),
                new FSTSParameter("Right", Second, false));
            var Resolved = TypeScriptModuleResolver.Resolve(Module);

            var Declaration = TsDeclarationEmitter.Emit(Resolved, Resolved.Functions);

            StringAssert.Contains(Declaration.Declaration,
                "import type * as FirstModule from \"./First.mjs\";");
            StringAssert.Contains(Declaration.Declaration,
                "import type * as SecondModule from \"./Second.mjs\";");
            StringAssert.Contains(Declaration.Declaration,
                "export function Use(Left: FirstModule.Shared.Item | null, Right: SecondModule.Shared.Item | null): FirstModule.Shared.Item | null;");
            Assert.IsFalse(Declaration.Declaration.Contains("import type { Shared }", StringComparison.Ordinal));
        }

        [TestMethod]
        public void ExternalDelegateFunctionLiteralImportsTransitiveModuleAliases()
        {
            var FunctionLiteral = "SecondModule.Shared.FOnX | ((arg0: FirstModule.Shared.Mode) => void)";
            var Delegate = new FSType(FTSTypeKind.Delegate, "AgentEngine::TDelegate<void(Shared::Mode)>",
                "AgentEngine::TDelegate<void(Shared::Mode)>", FunctionLiteral, false, false, false, 0,
                "Shared::FOnX", External: true, ImportSpecifier: "./Second.mjs",
                ExternalModule: "SecondModule",
                ExternalImports:
                [
                    new FExternalImport("FirstModule", "./First.mjs"),
                    new FExternalImport("SecondModule", "./Second.mjs"),
                ],
                DelegateFunctionType: "(arg0: FirstModule.Shared.Mode) => void");
            var Module = FunctionModule(IntType, new FSTSParameter("Callback", Delegate, false));
            var Resolved = TypeScriptModuleResolver.Resolve(Module);

            var Declaration = TsDeclarationEmitter.Emit(Resolved, Resolved.Functions);

            StringAssert.Contains(Declaration.Declaration,
                "import type * as FirstModule from \"./First.mjs\";");
            StringAssert.Contains(Declaration.Declaration,
                "import type * as SecondModule from \"./Second.mjs\";");
            StringAssert.Contains(Declaration.Declaration,
                "export function Use(Callback: SecondModule.Shared.FOnX | ((arg0: FirstModule.Shared.Mode) => void)): number;");
        }
    }
}
