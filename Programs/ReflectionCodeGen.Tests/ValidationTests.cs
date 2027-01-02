using System.Collections.Immutable;
using AgentEngine.ReflectionCodeGen;
using Microsoft.VisualStudio.TestTools.UnitTesting;

namespace ReflectionCodeGen.Tests
{
    [TestClass]
    public sealed class ValidationTests
    {
        private static FReflectedType Reflected(string Name, string Origin = "Test.h:1") =>
            new(Name, "Class", 0, ImmutableArray<string>.Empty,
                ImmutableArray<FReflectedProperty>.Empty,
                ImmutableArray<FMethod>.Empty, ImmutableArray<FConstructor>.Empty,
                ImmutableArray<FEnumValue>.Empty, Origin);

        private static FCommand Command(string Category, string Name, string[]? Parameters = null) =>
            new(Category, Name, "Fn", "", (Parameters ?? ["Value"]).ToImmutableArray(), "Test.h:1", false,
                ImmutableArray<string?>.Empty, ImmutableArray<string>.Empty, "int",
                ImmutableArray<FParameter>.Empty,
                new FResult("int", FValueKind.Integer, ImmutableArray<string>.Empty, false));

        private static FSTSType Type(string NativeName, string Name, string TSPath, string Origin,
            ImmutableArray<FSTSMethod> Methods = default, bool Subclassable = false) =>
            new(NativeName, Name, TSPath, "Class", Subclassable, "", Origin,
                ImmutableArray<FSTSProperty>.Empty, Methods.IsDefault ? ImmutableArray<FSTSMethod>.Empty : Methods,
                ImmutableArray<FSTSConstructor>.Empty, ImmutableArray<FSTSStaticValue>.Empty,
                ImmutableArray<FEnumValue>.Empty);

        private static FSTypeScriptModule Module(params FSTSType[] Types) =>
            new(Types.ToImmutableArray(), ImmutableArray<FSTSFunction>.Empty, ImmutableArray<FSTSStaticValue>.Empty);

        private static FSType VoidType => new(FTSTypeKind.Void, "void", "void", "void", false, false, false, 0);

        private static FSType IntType => new(FTSTypeKind.Integer, "int", "int", "number", false, false, false, 32);

        private static FSType CancellationTokenType => new(FTSTypeKind.CancellationToken,
            "AgentEngine::FCancellationToken", "AgentEngine::FCancellationToken", "CancellationInput",
            false, false, false, 0);

        private static FDelegateModel Delegate(string Name, bool Multicast, bool EventOnly, FSType? Return = null) =>
            new("Test::" + Name, Name, Name, "AgentEngine::TMulticastDelegate<void(int)>", "Test::" + Name,
                Multicast, EventOnly, Return ?? VoidType,
                ImmutableArray.Create(new FSTSParameter("arg0", IntType, false)), "", "Test.h:1");

        private static FSTypeScriptModule DelegateModule(params FDelegateModel[] Delegates) =>
            new(ImmutableArray<FSTSType>.Empty, ImmutableArray<FSTSFunction>.Empty,
                ImmutableArray<FSTSStaticValue>.Empty)
            {
                Delegates = Delegates.ToImmutableArray()
            };

        private static FSType DelegateType(string Name) =>
            new(FTSTypeKind.Delegate, "Test::" + Name, "Test::" + Name, Name, false, false, false, 0, "Test::" + Name);

        private static FSType VariantType(params FSType[] Alternatives) =>
            new(FTSTypeKind.Variant, "std::variant", "std::variant",
                string.Join(" | ", Alternatives.Select(Alternative => Alternative.TSType)),
                false, false, false, 0, Alternatives: Alternatives);

        private static FSTypeScriptModule FunctionModule(FSType Parameter)
        {
            var Function = new FSTSFunction("Test::Echo", "Echo", "Echo", "std::variant", IntType,
                ImmutableArray.Create(new FSTSParameter("Input", Parameter, false)), 0,
                ImmutableArray<string>.Empty, false, null, "", "Test.h:1");
            return new FSTypeScriptModule(ImmutableArray<FSTSType>.Empty, ImmutableArray.Create(Function),
                ImmutableArray<FSTSStaticValue>.Empty);
        }

        private static void AssertVariantAmbiguous(FSTypeScriptModule Module)
        {
            var Diagnostics = new DiagnosticBag();
            TypeScriptValidator.Validate(Module, Diagnostics);
            CollectionAssert.Contains(Diagnostics.Items.Select(Item => Item.Code).ToArray(),
                DiagnosticCodes.AmbiguousTypeScriptVariant);
        }

        [TestMethod]
        public void ReflectionValidatorReportsDuplicateTypes()
        {
            var Diagnostics = new DiagnosticBag();
            ReflectionValidator.Validate([Reflected("Test::A"), Reflected("Test::A", "Test.h:5")], Diagnostics);

            Assert.AreEqual(1, Diagnostics.ErrorCount);
            Assert.AreEqual(DiagnosticCodes.DuplicateReflectedType, Diagnostics.Items[0].Code);
        }

        [TestMethod]
        public void TypeScriptValidatorReportsInvalidCancellationTokenUse()
        {
            var Invalid = new FSTSFunction("Test::Token", "Token", "Token", "AgentEngine::FCancellationToken",
                CancellationTokenType, ImmutableArray<FSTSParameter>.Empty, 0, ImmutableArray<string>.Empty,
                false, null, "", "Test.h:1");
            var Module = new FSTypeScriptModule(ImmutableArray<FSTSType>.Empty, ImmutableArray.Create(Invalid),
                ImmutableArray<FSTSStaticValue>.Empty);
            var Diagnostics = new DiagnosticBag();
            TypeScriptValidator.Validate(Module, Diagnostics);

            CollectionAssert.Contains(Diagnostics.Items.Select(Item => Item.Code).ToArray(),
                DiagnosticCodes.InvalidCancellationTokenUse);
        }

        [TestMethod]
        public void TypeScriptValidatorAcceptsCancellationTokenParameter()
        {
            var Diagnostics = new DiagnosticBag();
            TypeScriptValidator.Validate(FunctionModule(CancellationTokenType), Diagnostics);

            Assert.AreEqual(0, Diagnostics.ErrorCount);
        }

        [TestMethod]
        public void TypeScriptValidatorRejectsReservedCancellationExportNames()
        {
            var Diagnostics = new DiagnosticBag();
            TypeScriptValidator.Validate(
                Module(Type("Test::Source", "CancellationSource", "CancellationSource", "Test.h:1")), Diagnostics);

            CollectionAssert.Contains(Diagnostics.Items.Select(Item => Item.Code).ToArray(),
                DiagnosticCodes.ReservedTypeScriptMember);
        }

        [TestMethod]
        public void CliValidatorReportsDuplicateCommandsAndFlags()
        {
            var Diagnostics = new DiagnosticBag();
            CliValidator.Validate(
            [
                Command("asset", "import", ["Value", "Value"]),
                Command("asset", "import")
            ], Diagnostics);

            CollectionAssert.Contains(Diagnostics.Items.Select(Item => Item.Code).ToArray(), DiagnosticCodes.DuplicateCommand);
            CollectionAssert.Contains(Diagnostics.Items.Select(Item => Item.Code).ToArray(), DiagnosticCodes.InvalidCliFlag);
        }

        [TestMethod]
        public void TypeScriptValidatorCollectsMultipleIndependentErrors()
        {
            var Diagnostics = new DiagnosticBag();
            var Bad = Type("Test::Bad", "Bad", "Bad-Name", "Test.h:3", Subclassable: true) with { IsFinal = true };
            TypeScriptValidator.Validate(Module(Bad), Diagnostics);

            var Codes = Diagnostics.Items.Select(Item => Item.Code).ToArray();
            CollectionAssert.Contains(Codes, DiagnosticCodes.InvalidTypeScriptIdentifier);
            CollectionAssert.Contains(Codes, DiagnosticCodes.InvalidTypeScriptInheritance);
            CollectionAssert.Contains(Codes, DiagnosticCodes.InvalidTypeScriptConstructor);
            Assert.IsTrue(Diagnostics.ErrorCount >= 3);
        }

        [TestMethod]
        public void TypeScriptValidatorReportsOverrideRules()
        {
            var Diagnostics = new DiagnosticBag();
            var Method = new FSTSMethod("Run", "Run", "Test::Host.Run", "Test::Host::Run", "void ()",
                new FSType(FTSTypeKind.Void, "void", "void", "void", false, false, false, 0),
                ImmutableArray<FSTSParameter>.Empty, 0, ImmutableArray<string>.Empty, false, true, "", "Test.h:9",
                PureVirtual: true)
            {
                IsVirtual = false,
                IsVariadic = true,
                IsRValueQualified = true
            };
            var Host = Type("Test::Host", "Host", "Host", "Test.h:2", ImmutableArray.Create(Method), true) with
            {
                IsFinal = true
            };
            TypeScriptValidator.Validate(Module(Host), Diagnostics);

            var Codes = Diagnostics.Items.Select(Item => Item.Code).ToArray();
            CollectionAssert.Contains(Codes, DiagnosticCodes.InvalidTypeScriptOverride);
            CollectionAssert.Contains(Codes, DiagnosticCodes.UnsupportedTypeScriptType);
        }

        [TestMethod]
        public void TypeScriptValidatorReportsDelegateConflicts()
        {
            var Diagnostics = new DiagnosticBag();
            TypeScriptValidator.Validate(DelegateModule(
                Delegate("FOnA", true, false),
                Delegate("FOnB", true, false)), Diagnostics);

            CollectionAssert.Contains(Diagnostics.Items.Select(Item => Item.Code).ToArray(),
                DiagnosticCodes.DuplicateTypeScriptType);
        }

        [TestMethod]
        public void TypeScriptValidatorReportsEventOnlyOnSingleCast()
        {
            var Diagnostics = new DiagnosticBag();
            TypeScriptValidator.Validate(DelegateModule(Delegate("FOnA", false, true)), Diagnostics);

            CollectionAssert.Contains(Diagnostics.Items.Select(Item => Item.Code).ToArray(),
                DiagnosticCodes.InvalidTypeScriptOption);
        }

        [TestMethod]
        public void TypeScriptValidatorReportsEventOnlyPropertyOnSingleCast()
        {
            var Diagnostics = new DiagnosticBag();
            var Single = Delegate("FOnSingle", false, false);
            var Property = new FSTSProperty("OnSingle", "OnSingle", "Test::Host.OnSingle", "Test::Host::OnSingle",
                DelegateType("FOnSingle"), true, false, "", "Test.h:3")
            {
                EventOnly = true
            };
            var Host = Type("Test::Host", "Host", "Test::Host", "Test.h:2") with
            {
                Properties = ImmutableArray.Create(Property)
            };
            var TestModule = new FSTypeScriptModule(ImmutableArray.Create(Host),
                ImmutableArray<FSTSFunction>.Empty, ImmutableArray<FSTSStaticValue>.Empty)
            {
                Delegates = ImmutableArray.Create(Single)
            };

            TypeScriptValidator.Validate(TestModule, Diagnostics);

            CollectionAssert.Contains(Diagnostics.Items.Select(Item => Item.Code).ToArray(),
                DiagnosticCodes.InvalidTypeScriptOption);
        }

        [TestMethod]
        public void TypeScriptValidatorReportsNonVoidMulticast()
        {
            var Diagnostics = new DiagnosticBag();
            TypeScriptValidator.Validate(DelegateModule(Delegate("FOnA", true, false, IntType)), Diagnostics);

            CollectionAssert.Contains(Diagnostics.Items.Select(Item => Item.Code).ToArray(),
                DiagnosticCodes.UnsupportedTypeScriptType);
        }

        [TestMethod]
        public void TypeScriptValidatorRejectsDelegateReturnAndStructField()
        {
            var Diagnostics = new DiagnosticBag();
            var Model = Delegate("FOnA", true, false);
            var Function = new FSTSFunction("Test::Get", "Get", "Get", "FOnA ()", DelegateType("FOnA"),
                ImmutableArray<FSTSParameter>.Empty, 0, ImmutableArray<string>.Empty, false, null, "", "Test.h:2");
            var Property = new FSTSProperty("OnA", "OnA", "Test::Box.OnA", "Test::Box::OnA",
                DelegateType("FOnA"), true, false, "", "Test.h:3");
            var Struct = new FSTSType("Test::Box", "Box", "Test::Box", "Struct", false, "", "Test.h:3",
                ImmutableArray.Create(Property), ImmutableArray<FSTSMethod>.Empty,
                ImmutableArray<FSTSConstructor>.Empty, ImmutableArray<FSTSStaticValue>.Empty,
                ImmutableArray<FEnumValue>.Empty);
            var Module = new FSTypeScriptModule(ImmutableArray.Create(Struct), ImmutableArray.Create(Function),
                ImmutableArray<FSTSStaticValue>.Empty)
            {
                Delegates = ImmutableArray.Create(Model)
            };

            TypeScriptValidator.Validate(Module, Diagnostics);

            var Codes = Diagnostics.Items.Select(Item => Item.Code).ToArray();
            CollectionAssert.Contains(Codes, DiagnosticCodes.UnsupportedTypeScriptType);
        }

        [TestMethod]
        public void TypeScriptValidatorRejectsAsyncOverride()
        {
            var Diagnostics = new DiagnosticBag();
            var Method = new FSTSMethod("Run", "Run", "Test::Host.Run", "Test::Host::Run", "void ()",
                VoidType, ImmutableArray<FSTSParameter>.Empty, 0, ImmutableArray<string>.Empty, false, true,
                "", "Test.h:2")
            {
                Async = true
            };
            var Host = Type("Test::Host", "Host", "Host", "Test.h:1", ImmutableArray.Create(Method), true);

            TypeScriptValidator.Validate(Module(Host), Diagnostics);

            CollectionAssert.Contains(Diagnostics.Items.Select(Item => Item.Code).ToArray(),
                DiagnosticCodes.InvalidTypeScriptOption);
        }

        [TestMethod]
        public void TypeScriptValidatorRejectsMulticastClassHandleParameter()
        {
            var Diagnostics = new DiagnosticBag();
            var Item = new FSType(FTSTypeKind.Class, "Test::Item*", "Test::Item", "Item", false, true, false, 0,
                "Test::Item");
            var Delegate = new FDelegateModel("Test::FOnA", "FOnA", "FOnA",
                "AgentEngine::TMulticastDelegate<void(Test::Item*)>", "Test::FOnA", true, false, VoidType,
                ImmutableArray.Create(new FSTSParameter("arg0", Item, false)), "", "Test.h:1");

            TypeScriptValidator.Validate(DelegateModule(Delegate), Diagnostics);

            CollectionAssert.Contains(Diagnostics.Items.Select(Item => Item.Code).ToArray(),
                DiagnosticCodes.UnsupportedTypeScriptType);
        }

        [TestMethod]
        public void TypeScriptValidatorReportsDuplicateExports()
        {
            var Diagnostics = new DiagnosticBag();
            var First = Type("Test::A", "A", "Same", "Test.h:1");
            var Second = Type("Test::B", "B", "Same", "Test.h:2");
            TypeScriptValidator.Validate(Module(First, Second), Diagnostics);

            CollectionAssert.Contains(Diagnostics.Items.Select(Item => Item.Code).ToArray(),
                DiagnosticCodes.DuplicateTypeScriptExport);
        }

        [TestMethod]
        public void VariantValidatorRejectsAmbiguousRuntimeCategories()
        {
            var Number = new FSType(FTSTypeKind.Number, "double", "double", "number", false, false, false, 64);
            var BigInt = new FSType(FTSTypeKind.Integer, "long long", "long long", "bigint", false, false, false, 64);
            var UBigInt = new FSType(FTSTypeKind.Integer, "unsigned long long", "unsigned long long", "bigint",
                false, false, false, 64);
            var String = new FSType(FTSTypeKind.String, "std::string", "std::string", "string", false, false, false, 0);
            var Enum = new FSType(FTSTypeKind.Enum, "Test::Mode", "Test::Mode", "Mode", false, false, false, 0,
                "Test::Mode");
            var StructA = new FSType(FTSTypeKind.Struct, "Test::A", "Test::A", "A", false, false, false, 0, "Test::A");
            var StructB = new FSType(FTSTypeKind.Struct, "Test::B", "Test::B", "B", false, false, false, 0, "Test::B");

            AssertVariantAmbiguous(FunctionModule(VariantType(IntType, Number)));
            AssertVariantAmbiguous(FunctionModule(VariantType(BigInt, UBigInt)));
            AssertVariantAmbiguous(FunctionModule(VariantType(String, Enum)));
            AssertVariantAmbiguous(FunctionModule(VariantType(StructA, StructB)));
        }

        [TestMethod]
        public void VariantValidatorAllowsDisjointCategories()
        {
            var String = new FSType(FTSTypeKind.String, "std::string", "std::string", "string", false, false, false, 0);
            var BigInt = new FSType(FTSTypeKind.Integer, "long long", "long long", "bigint", false, false, false, 64);
            var Diagnostics = new DiagnosticBag();
            TypeScriptValidator.Validate(FunctionModule(VariantType(IntType, String, BigInt)), Diagnostics);

            Assert.IsFalse(Diagnostics.Items.Any(Item => Item.Code == DiagnosticCodes.AmbiguousTypeScriptVariant));
            Assert.IsFalse(Diagnostics.Items.Any(Item => Item.Code == DiagnosticCodes.UnsupportedTypeScriptVariant));
        }

        [TestMethod]
        public void InterfaceValidatorReportsContractViolations()
        {
            var Property = new FSTSProperty("Value", "Value", "Test::Worker.Value", "Test::Worker::Value",
                IntType, false, false, "", "Test.h:2");
            var Method = new FSTSMethod("Run", "Run", "Test::Worker.Run", "Test::Worker::Run", "void ()",
                VoidType, ImmutableArray<FSTSParameter>.Empty, 0, ImmutableArray<string>.Empty, false, false,
                "", "Test.h:3");
            var Constructor = new FSTSConstructor("Worker()", ImmutableArray<FSTSParameter>.Empty, 0,
                "Test.h:1", ImmutableArray<string>.Empty, false);
            var Interface = new FSTSType("Test::Worker", "Worker", "Test::Worker", "Class", true, "", "Test.h:1",
                ImmutableArray.Create(Property), ImmutableArray.Create(Method), ImmutableArray.Create(Constructor),
                ImmutableArray<FSTSStaticValue>.Empty, ImmutableArray<FEnumValue>.Empty)
            {
                IsInterface = true,
                HasVirtualDestructor = false,
            };
            var Diagnostics = new DiagnosticBag();
            TypeScriptValidator.Validate(Module(Interface), Diagnostics);

            var Codes = Diagnostics.Items.Select(Item => Item.Code).ToArray();
            CollectionAssert.Contains(Codes, DiagnosticCodes.InvalidTypeScriptInterface);
        }

        [TestMethod]
        public void InterfaceValidatorAcceptsAbstractContract()
        {
            var Method = new FSTSMethod("Run", "Run", "Test::Worker.Run", "Test::Worker::Run", "void ()",
                VoidType, ImmutableArray<FSTSParameter>.Empty, 0, ImmutableArray<string>.Empty, false, true,
                "", "Test.h:3", PureVirtual: true)
            {
                IsVirtual = true,
            };
            var Constructor = new FSTSConstructor("Worker()", ImmutableArray<FSTSParameter>.Empty, 0,
                "Test.h:1", ImmutableArray<string>.Empty, true)
            {
                Access = AccessKind.Protected,
            };
            var Interface = new FSTSType("Test::Worker", "Worker", "Test::Worker", "Class", true, "", "Test.h:1",
                ImmutableArray<FSTSProperty>.Empty, ImmutableArray.Create(Method),
                ImmutableArray.Create(Constructor), ImmutableArray<FSTSStaticValue>.Empty,
                ImmutableArray<FEnumValue>.Empty)
            {
                IsInterface = true,
                HasVirtualDestructor = true,
                PureVirtuals = ImmutableArray.Create(new FSTSPureVirtual(FSTSSignatureKey.MethodKey(Method), "Run")),
            };
            var Diagnostics = new DiagnosticBag();
            TypeScriptValidator.Validate(Module(Interface), Diagnostics);

            Assert.IsFalse(Diagnostics.Items.Any(Item => Item.Code == DiagnosticCodes.InvalidTypeScriptInterface));
        }

        [TestMethod]
        public void InterfaceValidatorRejectsPublicConstructorEvenWhenProtectedIsForced()
        {
            var Constructor = new FSTSConstructor("Worker()", ImmutableArray<FSTSParameter>.Empty, 0,
                "Test.h:2", ImmutableArray<string>.Empty, true)
            {
                Access = AccessKind.Public,
            };
            var Interface = new FSTSType("Test::Worker", "Worker", "Test::Worker", "Class", true, "", "Test.h:1",
                ImmutableArray<FSTSProperty>.Empty, ImmutableArray<FSTSMethod>.Empty,
                ImmutableArray.Create(Constructor), ImmutableArray<FSTSStaticValue>.Empty,
                ImmutableArray<FEnumValue>.Empty)
            {
                IsInterface = true,
                HasVirtualDestructor = true,
            };
            var Diagnostics = new DiagnosticBag();

            TypeScriptValidator.Validate(Module(Interface), Diagnostics);

            CollectionAssert.Contains(Diagnostics.Items.Select(Item => Item.Code).ToArray(),
                DiagnosticCodes.InvalidTypeScriptInterface);
        }

        [TestMethod]
        public void InterfaceValidatorAcceptsInheritedVirtualDestructor()
        {
            var Base = new FSTSType("Test::Base", "Base", "Test.Base", "Class", true, "", "Test.h:1",
                ImmutableArray<FSTSProperty>.Empty, ImmutableArray<FSTSMethod>.Empty,
                ImmutableArray<FSTSConstructor>.Empty, ImmutableArray<FSTSStaticValue>.Empty,
                ImmutableArray<FEnumValue>.Empty)
            {
                IsInterface = true,
                HasVirtualDestructor = true,
            };
            var Constructor = new FSTSConstructor("Derived()", ImmutableArray<FSTSParameter>.Empty, 0,
                "Test.h:3", ImmutableArray<string>.Empty, true)
            {
                Access = AccessKind.Protected,
            };
            var Derived = new FSTSType("Test::Derived", "Derived", "Test.Derived", "Class", true, "", "Test.h:2",
                ImmutableArray<FSTSProperty>.Empty, ImmutableArray<FSTSMethod>.Empty,
                ImmutableArray.Create(Constructor), ImmutableArray<FSTSStaticValue>.Empty,
                ImmutableArray<FEnumValue>.Empty)
            {
                IsInterface = true,
                HasVirtualDestructor = false,
                BaseNativeName = "Test::Base",
            };
            var Diagnostics = new DiagnosticBag();

            TypeScriptValidator.Validate(Module(Base, Derived), Diagnostics);

            Assert.IsFalse(Diagnostics.Items.Any(Item => Item.Code == DiagnosticCodes.InvalidTypeScriptInterface));
        }

        [TestMethod]
        public void InterfaceValidatorRejectsDataBaseAndUnexportedPureVirtual()
        {
            var Base = Type("Test::Base", "Base", "Test.Base", "Test.h:1") with
            {
                Properties = ImmutableArray.Create(new FSTSProperty("Data", "Data", "Test.Base.Data",
                    "Test::Base::Data", IntType, false, false, "", "Test.h:1")),
            };
            var Constructor = new FSTSConstructor("Worker()", ImmutableArray<FSTSParameter>.Empty, 0,
                "Test.h:3", ImmutableArray<string>.Empty, true)
            {
                Access = AccessKind.Protected,
            };
            var Interface = new FSTSType("Test::Worker", "Worker", "Test.Worker", "Class", true, "", "Test.h:2",
                ImmutableArray<FSTSProperty>.Empty, ImmutableArray<FSTSMethod>.Empty,
                ImmutableArray.Create(Constructor), ImmutableArray<FSTSStaticValue>.Empty,
                ImmutableArray<FEnumValue>.Empty)
            {
                IsInterface = true,
                HasVirtualDestructor = true,
                BaseNativeName = "Test::Base",
                PureVirtuals = ImmutableArray.Create(new FSTSPureVirtual("Run||", "Run")),
            };
            var Diagnostics = new DiagnosticBag();

            TypeScriptValidator.Validate(Module(Base, Interface), Diagnostics);

            var InterfaceErrors = Diagnostics.Items
                .Where(Item => Item.Code == DiagnosticCodes.InvalidTypeScriptInterface).ToArray();
            Assert.AreEqual(2, InterfaceErrors.Length);
            Assert.IsTrue(InterfaceErrors.Any(Item => Item.Message.Contains("data members", StringComparison.Ordinal)));
            Assert.IsTrue(InterfaceErrors.Any(Item => Item.Message.Contains("Run", StringComparison.Ordinal)));
        }

        [TestMethod]
        public void SubclassableValidatorRejectsUnexportedPureVirtual()
        {
            var Host = Type("Test::Host", "Host", "Host", "Test.h:1", Subclassable: true) with
            {
                PureVirtuals = ImmutableArray.Create(new FSTSPureVirtual("Run||", "Run")),
            };
            var Diagnostics = new DiagnosticBag();

            TypeScriptValidator.Validate(Module(Host), Diagnostics);

            CollectionAssert.Contains(Diagnostics.Items.Select(Item => Item.Code).ToArray(),
                DiagnosticCodes.InvalidTypeScriptInheritance);
        }

        [TestMethod]
        public void DelegateValidatorChecksVariantAmbiguityAndMissingTypes()
        {
            var Number = new FSType(FTSTypeKind.Number, "double", "double", "number", false, false, false, 64);
            var Variant = VariantType(IntType, Number);
            var Ambiguous = new FDelegateModel("Test::FOnA", "FOnA", "FOnA",
                "AgentEngine::TMulticastDelegate<void(std::variant<int, double>)>", "Test::FOnA", true, false,
                VoidType, ImmutableArray.Create(new FSTSParameter("arg0", Variant, false)), "", "Test.h:1");
            var MissingType = new FSType(FTSTypeKind.Class, "Test::Missing*", "Test::Missing", "Missing",
                false, true, false, 0, "Test::Missing");
            var Missing = new FDelegateModel("Test::FOnB", "FOnB", "FOnB",
                "AgentEngine::TMulticastDelegate<void(Test::Missing*)>", "Test::FOnB", true, false,
                VoidType, ImmutableArray.Create(new FSTSParameter("arg0", MissingType, false)), "", "Test.h:2");
            var Diagnostics = new DiagnosticBag();

            TypeScriptValidator.Validate(DelegateModule(Ambiguous, Missing), Diagnostics);

            var Codes = Diagnostics.Items.Select(Item => Item.Code).ToArray();
            CollectionAssert.Contains(Codes, DiagnosticCodes.AmbiguousTypeScriptVariant);
            CollectionAssert.Contains(Codes, DiagnosticCodes.MissingTypeScriptType);
        }

        [TestMethod]
        public void VariantValidatorRejectsMonostateOutsideVariantAndFixedSpan()
        {
            var Monostate = new FSType(FTSTypeKind.Monostate, "std::monostate", "std::monostate",
                "undefined", false, false, false, 0);
            var Diagnostics = new DiagnosticBag();
            TypeScriptValidator.Validate(FunctionModule(Monostate), Diagnostics);
            CollectionAssert.Contains(Diagnostics.Items.Select(Item => Item.Code).ToArray(),
                DiagnosticCodes.UnsupportedTypeScriptType);

            var FixedSpan = new FSType(FTSTypeKind.ByteBuffer, "std::span<const std::byte, 4>",
                "std::span<const std::byte, 4>", "Uint8Array", false, false, false, 0, ByteView: true);
            var SpanDiagnostics = new DiagnosticBag();
            TypeScriptValidator.Validate(FunctionModule(FixedSpan), SpanDiagnostics);
            CollectionAssert.Contains(SpanDiagnostics.Items.Select(Item => Item.Code).ToArray(),
                DiagnosticCodes.UnsupportedTypeScriptType);

            var String = new FSType(FTSTypeKind.String, "std::string", "std::string", "string",
                false, false, false, 0);
            var Allowed = new DiagnosticBag();
            TypeScriptValidator.Validate(FunctionModule(VariantType(Monostate, String)), Allowed);
            Assert.IsFalse(Allowed.Items.Any(Item => Item.Code == DiagnosticCodes.UnsupportedTypeScriptType));
        }

        [TestMethod]
        public void ExternalEventOnlyPropertyRequiresMulticastDelegate()
        {
            var Single = new FSType(FTSTypeKind.Delegate, "Test::FOnSingle", "Test::FOnSingle",
                "UpMod.Test.FOnSingle", false, false, false, 0, "Test::FOnSingle",
                External: true, ImportSpecifier: "./Up.mjs", ExternalModule: "UpMod",
                ExternalImports: [new FExternalImport("UpMod", "./Up.mjs")], Multicast: false,
                DelegateFunctionType: "(arg0: number) => void");
            var Property = new FSTSProperty("OnSingle", "OnSingle", "Host.OnSingle", "Test::Host::OnSingle",
                Single, true, false, "", "Test.h:3")
            {
                EventOnly = true
            };
            var Host = Type("Test::Host", "Host", "Host", "Test.h:2") with
            {
                Properties = ImmutableArray.Create(Property),
            };
            var Diagnostics = new DiagnosticBag();

            TypeScriptValidator.Validate(Module(Host), Diagnostics);

            CollectionAssert.Contains(Diagnostics.Items.Select(Item => Item.Code).ToArray(),
                DiagnosticCodes.InvalidTypeScriptOption);
        }
    }
}
