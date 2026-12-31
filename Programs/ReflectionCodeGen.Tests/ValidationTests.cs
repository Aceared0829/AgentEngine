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
                ImmutableArray<(string Name, string Type, bool bReadOnly, string Description)>.Empty,
                ImmutableArray<FMethod>.Empty, ImmutableArray<FConstructor>.Empty,
                ImmutableArray<(string Name, string Value)>.Empty, Origin);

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
                ImmutableArray<(string Name, string Value)>.Empty);

        private static FSTypeScriptModule Module(params FSTSType[] Types) =>
            new(Types.ToImmutableArray(), ImmutableArray<FSTSFunction>.Empty, ImmutableArray<FSTSStaticValue>.Empty);

        [TestMethod]
        public void ReflectionValidatorReportsDuplicateTypes()
        {
            var Diagnostics = new DiagnosticBag();
            ReflectionValidator.Validate([Reflected("Test::A"), Reflected("Test::A", "Test.h:5")], Diagnostics);

            Assert.AreEqual(1, Diagnostics.ErrorCount);
            Assert.AreEqual(DiagnosticCodes.DuplicateReflectedType, Diagnostics.Items[0].Code);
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
        public void TypeScriptValidatorReportsDuplicateExports()
        {
            var Diagnostics = new DiagnosticBag();
            var First = Type("Test::A", "A", "Same", "Test.h:1");
            var Second = Type("Test::B", "B", "Same", "Test.h:2");
            TypeScriptValidator.Validate(Module(First, Second), Diagnostics);

            CollectionAssert.Contains(Diagnostics.Items.Select(Item => Item.Code).ToArray(),
                DiagnosticCodes.DuplicateTypeScriptExport);
        }
    }
}
