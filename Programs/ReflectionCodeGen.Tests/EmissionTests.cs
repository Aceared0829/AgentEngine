using System.Collections.Immutable;
using AgentEngine.ReflectionCodeGen;
using Microsoft.VisualStudio.TestTools.UnitTesting;

namespace ReflectionCodeGen.Tests
{
    [TestClass]
    public sealed class EmissionTests
    {
        private static FSType IntType => new(FTSTypeKind.Integer, "int", "int", "number", false, false, false, 32);

        private static FSType VoidType => new(FTSTypeKind.Void, "void", "void", "void", false, false, false, 0);

        private static FCommand Command() => new("cat", "sum", "Test::Sum", "", ImmutableArray.Create("Value"), "Test.h:2",
            false, ImmutableArray<string?>.Empty, ImmutableArray.Create("int"), "int",
            ImmutableArray.Create(new FParameter("Value", "int", null, FValueKind.Integer, ImmutableArray<string>.Empty)),
            new FResult("int", FValueKind.Integer, ImmutableArray<string>.Empty, false));

        private static FSTSType HostType() => new("Test::Host", "Host", "Host", "Class", false, "", "Test.h:1",
            ImmutableArray<FSTSProperty>.Empty, ImmutableArray<FSTSMethod>.Empty, ImmutableArray<FSTSConstructor>.Empty,
            ImmutableArray<FSTSStaticValue>.Empty, ImmutableArray<FEnumValue>.Empty);

        private static FSTSFunction SumFunction() => new("Test::Sum", "Sum", "Sum", "int (int)", IntType,
            ImmutableArray.Create(new FSTSParameter("Value", IntType, false)), 0, ImmutableArray<string>.Empty,
            false, null, "", "Test.h:2");

        private static FSTypeScriptModule Module(params FSTSType[] Types) =>
            new(Types.ToImmutableArray(), ImmutableArray<FSTSFunction>.Empty, ImmutableArray<FSTSStaticValue>.Empty);

        [TestMethod]
        public void BodyEmitterEmitsFriendAndSuperAlias()
        {
            var Type = new FReflectedType("Test::Derived", "Class", 7, ImmutableArray.Create("Test::Base"),
                ImmutableArray<FReflectedProperty>.Empty,
                ImmutableArray<FMethod>.Empty, ImmutableArray<FConstructor>.Empty,
                ImmutableArray<FEnumValue>.Empty, "Test.h:1");

            string Text = CppBodyEmitter.Emit("AGENT_FILE_TEST", [Type]);

            StringAssert.Contains(Text, "friend struct ::AgentEngine::Detail::TypeAccess<::Test::Derived>;");
            StringAssert.Contains(Text, "using Super = ::Test::Base;");
            StringAssert.Contains(Text, "#define AGENT_FILE_TEST_7");
        }

        [TestMethod]
        public void ReflectionEmitterEmitsTypeAndCliRegistrationWithoutNodeHeaders()
        {
            var Type = new FReflectedType("Test::Host", "Class", 0, ImmutableArray<string>.Empty,
                ImmutableArray<FReflectedProperty>.Empty,
                ImmutableArray<FMethod>.Empty, ImmutableArray<FConstructor>.Empty,
                ImmutableArray<FEnumValue>.Empty, "Test.h:1");

            string? Text = CppReflectionEmitter.Emit("Probe", ["Test.h"], [Command()], [Type]);

            Assert.IsNotNull(Text);
            StringAssert.Contains(Text, "RegisterProbeTypes");
            StringAssert.Contains(Text, "RegisterProbeCLI");
            StringAssert.Contains(Text, "AgentEngine::Detail::TypeAccess<::Test::Host>");
            Assert.IsFalse(Text.Contains("node_api.h", StringComparison.Ordinal));
        }

        [TestMethod]
        public void CliEmitterEmitsCommandTable()
        {
            string Text = CliEmitter.EmitRegistration("Probe", [Command()]);

            StringAssert.Contains(Text, "RegisterProbeCLI");
            StringAssert.Contains(Text, "std::vector<AgentEngine::Command> Entries;");
            StringAssert.Contains(Text, "\"cat\", \"sum\"");
        }

        [TestMethod]
        public void TypeScriptEmittersShareOneModel()
        {
            var Module = new FSTypeScriptModule(ImmutableArray.Create(HostType()), ImmutableArray.Create(SumFunction()),
                ImmutableArray<FSTSStaticValue>.Empty);

            string? Adapter = TsAdapterEmitter.EmitAdapter("Probe", Module, ["Test.h"], out var Accessors);
            var Declaration = TsDeclarationEmitter.Emit(Module, Module.Functions.Concat(Accessors).ToList());
            string Bootstrap = TsBootstrapEmitter.Emit("Probe", Declaration.TopLevel);

            Assert.IsNotNull(Adapter);
            StringAssert.Contains(Adapter, "RegisterProbeTS");
            Assert.IsFalse(Adapter.Contains("node_api.h", StringComparison.Ordinal));
            StringAssert.Contains(Declaration.Declaration, "export class Host");
            StringAssert.Contains(Declaration.Declaration, "export function Sum");
            StringAssert.Contains(Bootstrap, "export const Host = native.Host;");
        }

        [TestMethod]
        public void CancellationDeclarationsExposeSourceAndToken()
        {
            var Token = new FSType(FTSTypeKind.CancellationToken, "AgentEngine::FCancellationToken",
                "AgentEngine::FCancellationToken", "CancellationInput", false, false, false, 0);
            var Function = new FSTSFunction("Test::Wait", "Wait", "Wait", "int (AgentEngine::FCancellationToken)",
                IntType, ImmutableArray.Create(new FSTSParameter("Token", Token, false)), 0,
                ImmutableArray<string>.Empty, false, null, "", "Test.h:1");
            var Module = new FSTypeScriptModule(ImmutableArray<FSTSType>.Empty, ImmutableArray.Create(Function),
                ImmutableArray<FSTSStaticValue>.Empty);

            var Declaration = TsDeclarationEmitter.Emit(Module, Module.Functions);

            StringAssert.Contains(Declaration.Declaration, "export class CancellationSource");
            StringAssert.Contains(Declaration.Declaration, "readonly cancelled: boolean;");
            StringAssert.Contains(Declaration.Declaration, "export type CancellationInput");
            StringAssert.Contains(Declaration.Declaration,
                "export function Wait(Token: CancellationInput | undefined)");
            CollectionAssert.Contains(Declaration.TopLevel, "CancellationSource");
        }

        [TestMethod]
        public void DelegateAliasAndDescriptorAreGenerated()
        {
            var Delegate = new FDelegateModel("Test::FOnPing", "FOnPing", "FOnPing",
                "AgentEngine::TMulticastDelegate<void(int)>", "Test::FOnPing", true, true, VoidType,
                ImmutableArray.Create(new FSTSParameter("arg0", IntType, false)), "", "Test.h:1")
            {
                ThreadSafe = true
            };
            var Module = new FSTypeScriptModule(ImmutableArray<FSTSType>.Empty, ImmutableArray<FSTSFunction>.Empty,
                ImmutableArray<FSTSStaticValue>.Empty)
            {
                Delegates = ImmutableArray.Create(Delegate)
            };

            var Declaration = TsDeclarationEmitter.Emit(Module, []);
            string? Adapter = TsAdapterEmitter.EmitAdapter("Probe", Module, ["Test.h"], out _);

            StringAssert.Contains(Declaration.Declaration,
                "export type FOnPing = EventDelegate<(arg0: number) => void>;");
            Assert.IsNotNull(Adapter);
            StringAssert.Contains(Adapter, "struct DelegateOps_0");
            StringAssert.Contains(Adapter, "Entry.Name = \"FOnPing\";");
            StringAssert.Contains(Adapter, "Entry.EventOnly = true;");
            StringAssert.Contains(Adapter, "Entry.ThreadSafe = true;");
            StringAssert.Contains(Adapter, "Registry.AddDelegate(std::move(Entry))");
            StringAssert.Contains(Adapter, "Source ? Source->Clone()");
            Assert.IsFalse(Adapter.Contains("node_api.h", StringComparison.Ordinal));
        }

        [TestMethod]
        public void PropertyLevelEventEmitsEventDelegateViewAndFlag()
        {
            var Delegate = new FDelegateModel("Test::FOnNotify", "FOnNotify", "FOnNotify",
                "AgentEngine::TMulticastDelegate<void(int)>", "Test::FOnNotify", true, false, VoidType,
                ImmutableArray.Create(new FSTSParameter("arg0", IntType, false)), "", "Test.h:1");
            var DelegateType = new FSType(FTSTypeKind.Delegate, "Test::FOnNotify", "Test::FOnNotify",
                "FOnNotify", false, false, false, 0, "Test::FOnNotify");
            var Property = new FSTSProperty("OnNotifyEvent", "OnNotifyEvent", "Host.OnNotifyEvent",
                "Test::Host::OnNotifyEvent", DelegateType, true, false, "", "Test.h:3")
            {
                EventOnly = true
            };
            var Host = HostType() with { Properties = ImmutableArray.Create(Property) };
            var RawModule = new FSTypeScriptModule(ImmutableArray.Create(Host),
                ImmutableArray<FSTSFunction>.Empty, ImmutableArray<FSTSStaticValue>.Empty)
            {
                Delegates = ImmutableArray.Create(Delegate)
            };
            var Resolved = TypeScriptModuleResolver.Resolve(RawModule);

            var Declaration = TsDeclarationEmitter.Emit(Resolved, []);
            string? Adapter = TsAdapterEmitter.EmitAdapter("Probe", Resolved, ["Test.h"], out _);

            StringAssert.Contains(Declaration.Declaration,
                "readonly OnNotifyEvent: EventDelegate<(arg0: number) => void>;");
            Assert.IsNotNull(Adapter);
            StringAssert.Contains(Adapter, "TI::NativeDelegate{State->State, State->Type, true}");
        }

        [TestMethod]
        public void AsyncFunctionEmitsPromiseAndAsyncDescriptor()
        {
            var Function = new FSTSFunction("Test::Compute", "Compute", "Compute", "int (int)", IntType,
                ImmutableArray.Create(new FSTSParameter("Value", IntType, false)), 0,
                ImmutableArray<string>.Empty, false, null, "", "Test.h:1")
            {
                Async = true
            };
            var Module = new FSTypeScriptModule(ImmutableArray<FSTSType>.Empty, ImmutableArray.Create(Function),
                ImmutableArray<FSTSStaticValue>.Empty);

            var Declaration = TsDeclarationEmitter.Emit(Module, Module.Functions);
            string? Adapter = TsAdapterEmitter.EmitAdapter("Probe", Module, ["Test.h"], out _);

            StringAssert.Contains(Declaration.Declaration,
                "export function Compute(Value: number): Promise<number>;");
            Assert.IsNotNull(Adapter);
            StringAssert.Contains(Adapter, "auto Entry = TI::AsyncFunction{};");
            StringAssert.Contains(Adapter, "Registry.AddAsyncFunction(std::move(Entry))");
        }

        [TestMethod]
        public void VariantByteBufferAndInterfaceArtifactsAreGenerated()
        {
            var StringType = new FSType(FTSTypeKind.String, "std::string", "std::string", "string", false, false, false, 0);
            var Variant = new FSType(FTSTypeKind.Variant, "std::variant<int, std::string>",
                "std::variant<int, std::string>", "number | string", false, false, false, 0,
                Alternatives: [IntType, StringType]);
            var Bytes = new FSType(FTSTypeKind.ByteBuffer, "AgentEngine::FByteBuffer",
                "AgentEngine::FByteBuffer", "Uint8Array", false, false, false, 0);
            var Echo = new FSTSFunction("Test::EchoVariant", "EchoVariant", "EchoVariant",
                "std::variant<int, std::string> (std::variant<int, std::string>)", Variant,
                ImmutableArray.Create(new FSTSParameter("Input", Variant, false)), 0,
                ImmutableArray<string>.Empty, false, null, "", "Test.h:1");
            var SumBytes = new FSTSFunction("Test::SumBytes", "SumBytes", "SumBytes",
                "int (AgentEngine::FByteBuffer)", IntType,
                ImmutableArray.Create(new FSTSParameter("Input", Bytes, false)), 0,
                ImmutableArray<string>.Empty, false, null, "", "Test.h:2");
            var Run = new FSTSMethod("Run", "Run", "Test::Contract.Run", "Test::Contract::Run", "void ()",
                VoidType, ImmutableArray<FSTSParameter>.Empty, 0, ImmutableArray<string>.Empty, false, true,
                "", "Test.h:3", PureVirtual: true)
            {
                IsVirtual = true,
            };
            var Constructor = new FSTSConstructor("Contract()", ImmutableArray<FSTSParameter>.Empty, 0,
                "Test.h:3", ImmutableArray<string>.Empty, true);
            var Contract = new FSTSType("Test::Contract", "Contract", "Contract", "Class", true, "", "Test.h:3",
                ImmutableArray<FSTSProperty>.Empty, ImmutableArray.Create(Run), ImmutableArray.Create(Constructor),
                ImmutableArray<FSTSStaticValue>.Empty, ImmutableArray<FEnumValue>.Empty)
            {
                IsInterface = true,
                HasVirtualDestructor = true,
            };
            var Module = new FSTypeScriptModule(ImmutableArray.Create(Contract),
                ImmutableArray.Create(Echo, SumBytes), ImmutableArray<FSTSStaticValue>.Empty);
            var Resolved = TypeScriptModuleResolver.Resolve(Module);

            var Declaration = TsDeclarationEmitter.Emit(Resolved, Resolved.Functions);
            string? Adapter = TsAdapterEmitter.EmitAdapter("Probe", Resolved, ["Test.h"], out _);
            string Bootstrap = TsBootstrapEmitter.Emit("Probe", Declaration.TopLevel);

            StringAssert.Contains(Declaration.Declaration,
                "export function EchoVariant(Input: number | string): number | string;");
            StringAssert.Contains(Declaration.Declaration,
                "export function SumBytes(Input: Uint8Array): number;");
            StringAssert.Contains(Declaration.Declaration, "export abstract class Contract");
            StringAssert.Contains(Declaration.Declaration, "abstract Run(): void;");
            Assert.IsNotNull(Adapter);
            StringAssert.Contains(Adapter, "ValueKind::Variant");
            StringAssert.Contains(Adapter, "ValueKind::Bytes");
            StringAssert.Contains(Adapter, "Entry.Subclassable = true;");
            StringAssert.Contains(Adapter, "Entry.ConstructorPublic = {false};");
            StringAssert.Contains(Bootstrap, "export const Contract = native.Contract;");
        }

        [TestMethod]
        public void EmptyTypeScriptModuleStillPublishesValidArtifacts()
        {
            var Module = new FSTypeScriptModule(ImmutableArray<FSTSType>.Empty, ImmutableArray<FSTSFunction>.Empty,
                ImmutableArray<FSTSStaticValue>.Empty);

            string? Adapter = TsAdapterEmitter.EmitAdapter("Probe", Module, [], out _);
            var Declaration = TsDeclarationEmitter.Emit(Module, []);
            string Bootstrap = TsBootstrapEmitter.Emit("Probe", Declaration.TopLevel);

            Assert.IsNotNull(Adapter);
            StringAssert.Contains(Adapter, "RegisterProbeTS");
            StringAssert.Contains(Declaration.Declaration, "export class DelegateHandle");
            StringAssert.Contains(Declaration.Declaration, "export class MulticastDelegate");
            StringAssert.Contains(Bootstrap, "export const DelegateHandle = native.DelegateHandle;");
        }

        [TestMethod]
        public void ExternalEventOnlyPropertyWrapsEventDelegateAndImportsModuleAlias()
        {
            var Delegate = new FSType(FTSTypeKind.Delegate, "AgentEngine::TMulticastDelegate<void(int)>",
                "AgentEngine::TMulticastDelegate<void(int)>", "UpMod.Test.FOnNotify", false, false, false, 0,
                "Test::FOnNotify", External: true, ImportSpecifier: "./Up.mjs", ExternalModule: "UpMod",
                ExternalImports: [new FExternalImport("UpMod", "./Up.mjs")], Multicast: true,
                DelegateFunctionType: "(arg0: number) => void");
            var Property = new FSTSProperty("OnNotify", "OnNotify", "Host.OnNotify", "Test::Host::OnNotify",
                Delegate, true, false, "", "Test.h:3")
            {
                EventOnly = true
            };
            var Host = HostType() with { Properties = ImmutableArray.Create(Property) };
            var Module = new FSTypeScriptModule(ImmutableArray.Create(Host), ImmutableArray<FSTSFunction>.Empty,
                ImmutableArray<FSTSStaticValue>.Empty);
            var Resolved = TypeScriptModuleResolver.Resolve(Module);

            var Declaration = TsDeclarationEmitter.Emit(Resolved, []);

            StringAssert.Contains(Declaration.Declaration,
                "import type * as UpMod from \"./Up.mjs\";");
            StringAssert.Contains(Declaration.Declaration,
                "readonly OnNotify: EventDelegate<(arg0: number) => void>;");

            var Diagnostics = new DiagnosticBag();
            TypeScriptValidator.Validate(Resolved, Diagnostics);
            Assert.IsFalse(Diagnostics.Items.Any(Item => Item.Code == DiagnosticCodes.InvalidTypeScriptOption));
        }

        [TestMethod]
        public void ReadOnlyDerivedInterfaceExtendsReadOnlyBase()
        {
            var Base = new FSTSType("Test::Base", "Base", "Test.Base", "Class", false, "", "Test.h:1",
                ImmutableArray<FSTSProperty>.Empty, ImmutableArray<FSTSMethod>.Empty,
                ImmutableArray<FSTSConstructor>.Empty, ImmutableArray<FSTSStaticValue>.Empty,
                ImmutableArray<FEnumValue>.Empty);
            var Derived = new FSTSType("Test::Derived", "Derived", "Test.Derived", "Class", false, "", "Test.h:2",
                ImmutableArray<FSTSProperty>.Empty, ImmutableArray<FSTSMethod>.Empty,
                ImmutableArray<FSTSConstructor>.Empty, ImmutableArray<FSTSStaticValue>.Empty,
                ImmutableArray<FEnumValue>.Empty)
            {
                BaseNativeName = "Test::Base",
            };
            var Module = new FSTypeScriptModule(ImmutableArray.Create(Base, Derived),
                ImmutableArray<FSTSFunction>.Empty, ImmutableArray<FSTSStaticValue>.Empty);
            var Resolved = TypeScriptModuleResolver.Resolve(Module);

            var Declaration = TsDeclarationEmitter.Emit(Resolved, []);

            StringAssert.Contains(Declaration.Declaration, "export class Derived extends Base {");
            StringAssert.Contains(Declaration.Declaration,
                "export interface ReadOnlyDerived extends ReadOnlyBase {");
        }

        [TestMethod]
        public void ExternalBaseReadOnlyInterfaceUsesModuleQualifiedBase()
        {
            var Derived = new FSTSType("Down::Derived", "Derived", "Down.Derived", "Class", false, "", "Down.h:1",
                ImmutableArray<FSTSProperty>.Empty, ImmutableArray<FSTSMethod>.Empty,
                ImmutableArray<FSTSConstructor>.Empty, ImmutableArray<FSTSStaticValue>.Empty,
                ImmutableArray<FEnumValue>.Empty)
            {
                BaseNativeName = "Up::Base",
                BaseTSType = "UpMod.Up.Base",
                BaseImportSpecifier = "./Up.mjs",
                BaseExternalModule = "UpMod",
            };
            var Module = new FSTypeScriptModule(ImmutableArray.Create(Derived),
                ImmutableArray<FSTSFunction>.Empty, ImmutableArray<FSTSStaticValue>.Empty);
            var Resolved = TypeScriptModuleResolver.Resolve(Module);

            var Declaration = TsDeclarationEmitter.Emit(Resolved, []);

            StringAssert.Contains(Declaration.Declaration,
                "import type * as UpMod from \"./Up.mjs\";");
            StringAssert.Contains(Declaration.Declaration, "export class Derived extends UpMod.Up.Base {");
            StringAssert.Contains(Declaration.Declaration,
                "export interface ReadOnlyDerived extends UpMod.Up.ReadOnlyBase {");
        }
    }
}
