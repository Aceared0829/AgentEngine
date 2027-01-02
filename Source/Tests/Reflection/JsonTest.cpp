#include "JsonTypes.h"

#include <AgentEngine/Reflection/Json.h>
#include <AgentEngine/Reflection/Types.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

AgentEngine::RegistrationResult RegisterAgentJsonReflectionTestsTypes(AgentEngine::TypeRegistry& Registry);

namespace
{
    int Failures = 0;

    enum class LocalColor { A };

    AgentEngine::TypeInfo ReplacementBase;

    std::expected<AgentEngine::FJsonValue, AgentEngine::FJsonError> SwapBaseSnapshot(
        const std::any&, const AgentEngine::TypeRegistry*, const AgentEngine::FJsonSerializeOptions&,
        std::string_view, int)
    {
        AgentEngine::PublishJsonType(ReplacementBase);
        return AgentEngine::FJsonValue("label");
    }

    const AgentEngine::FJsonPropertyCodec SnapshotSwapCodec{
        nullptr, nullptr, nullptr, &SwapBaseSnapshot, nullptr, nullptr, false};

    struct VirtualBranchA : virtual Test::VirtualBase {};
    struct VirtualBranchB : virtual Test::VirtualBase {};
    struct VirtualDiamond : VirtualBranchA, VirtualBranchB {};

    AgentEngine::TypeInfo ReplacementVirtualBase;
    bool bPublishVirtualBaseOnUpcast = false;

    AgentEngine::ObjectView UpcastVirtualBranchA(const AgentEngine::ObjectView& View)
    {
        const auto* Value = static_cast<const VirtualBranchA*>(View.Address());
        auto Parent = AgentEngine::TypeRegistry::MakeView(
            static_cast<const Test::VirtualBase*>(Value), typeid(Test::VirtualBase), false);
        if (bPublishVirtualBaseOnUpcast)
        {
            bPublishVirtualBaseOnUpcast = false;
            AgentEngine::PublishJsonType(ReplacementVirtualBase);
        }
        return Parent;
    }

    AgentEngine::ObjectView UpcastVirtualBranchB(const AgentEngine::ObjectView& View)
    {
        const auto* Value = static_cast<const VirtualBranchB*>(View.Address());
        return AgentEngine::TypeRegistry::MakeView(
            static_cast<const Test::VirtualBase*>(Value), typeid(Test::VirtualBase), false);
    }

    AgentEngine::ObjectView UpcastVirtualBranchAFromDiamond(const AgentEngine::ObjectView& View)
    {
        const auto* Value = static_cast<const VirtualDiamond*>(View.Address());
        return AgentEngine::TypeRegistry::MakeView(
            static_cast<const VirtualBranchA*>(Value), typeid(VirtualBranchA), false);
    }

    AgentEngine::ObjectView UpcastVirtualBranchBFromDiamond(const AgentEngine::ObjectView& View)
    {
        const auto* Value = static_cast<const VirtualDiamond*>(View.Address());
        return AgentEngine::TypeRegistry::MakeView(
            static_cast<const VirtualBranchB*>(Value), typeid(VirtualBranchB), false);
    }

    bool operator<(LocalColor Left, LocalColor Right)
    {
        return static_cast<int>(Left) < static_cast<int>(Right);
    }

    void Expect(bool Condition, const char* Message)
    {
        if (Condition)
            return;
        ++Failures;
        std::fprintf(stderr, "FAIL: %s\n", Message);
    }

    const char* CodeName(AgentEngine::EJsonErrorCode Code)
    {
        using enum AgentEngine::EJsonErrorCode;
        switch (Code)
        {
        case TypeMismatch: return "TypeMismatch";
        case OutOfRange: return "OutOfRange";
        case NonFiniteNumber: return "NonFiniteNumber";
        case UnknownField: return "UnknownField";
        case MissingField: return "MissingField";
        case InvalidEnum: return "InvalidEnum";
        case InvalidBase64: return "InvalidBase64";
        case AmbiguousVariant: return "AmbiguousVariant";
        case UnsupportedMapKey: return "UnsupportedMapKey";
        case DuplicateItem: return "DuplicateItem";
        case DepthExceeded: return "DepthExceeded";
        case NotConstructible: return "NotConstructible";
        case UnsupportedType: return "UnsupportedType";
        case UnknownType: return "UnknownType";
        }
        return "Unknown";
    }

    template<class T>
    void ExpectCode(const T& Result, AgentEngine::EJsonErrorCode Code, std::string_view Path, const char* Message)
    {
        if (!Result.has_value() && Result.error().Code == Code && Result.error().Path == Path)
            return;
        ++Failures;
        if (Result.has_value())
            std::fprintf(stderr, "FAIL: %s (expected %s at '%.*s', got success)\n", Message, CodeName(Code),
                         static_cast<int>(Path.size()), Path.data());
        else
            std::fprintf(stderr, "FAIL: %s (expected %s at '%.*s', got %s at '%s')\n", Message, CodeName(Code),
                         static_cast<int>(Path.size()), Path.data(), CodeName(Result.error().Code),
                         Result.error().Path.c_str());
    }

    AgentEngine::FJsonValue MustParse(std::string_view Text, const char* Message)
    {
        auto Parsed = AgentEngine::FJsonValue::Parse(Text);
        Expect(Parsed.has_value(), Message);
        return Parsed ? std::move(*Parsed) : AgentEngine::FJsonValue{};
    }
}

int main()
{
    using namespace AgentEngine;
    using enum EJsonErrorCode;

    struct NotReflected { int X = 0; };
    ExpectCode(ToJson(NotReflected{}), UnknownType, "", "unregistered class has no JSON conversion");
    ExpectCode(FromJson<NotReflected>(FJsonValue::Object{}), UnknownType, "", "unregistered class cannot be read");
    ExpectCode(BuildJsonSchema<NotReflected>(), UnknownType, "", "unregistered class has no schema");

    {
        auto Schema = BuildJsonSchema<int>();
        Expect(Schema && Schema->IsObject() && Schema->AsObject().at("type").AsString() == "integer", "int schema is integer");
        Expect(Schema && Schema->AsObject().at("minimum").AsInteger() < 0, "signed integer schema has a negative minimum");
        auto Boolean = BuildJsonSchema<bool>();
        Expect(Boolean && Boolean->AsObject().at("type").AsString() == "boolean", "bool schema");
        auto Bytes = BuildJsonSchema<FByteBuffer>();
        Expect(Bytes && Bytes->AsObject().at("contentEncoding").AsString() == "base64", "byte buffer schema is base64");
        auto Fixed = BuildJsonSchema<std::array<int, 2>>();
        Expect(Fixed && Fixed->AsObject().at("minItems").AsInteger() == 2 &&
               Fixed->AsObject().at("maxItems").AsInteger() == 2, "std::array schema fixes the length");
        auto Unique = BuildJsonSchema<std::set<int>>();
        Expect(Unique && Unique->AsObject().at("uniqueItems").AsBoolean(), "set schema requires unique items");
    }

    Expect(FromJson<bool>(MustParse("true", "parse true")) == true, "bool true");
    Expect(FromJson<bool>(MustParse("false", "parse false")) == false, "bool false");
    ExpectCode(FromJson<bool>(MustParse("1", "parse one")), TypeMismatch, "", "bool rejects integers");
    Expect(FromJson<int>(MustParse("2147483647", "parse max int")) == 2147483647, "int32 max");
    ExpectCode(FromJson<int>(MustParse("2147483648", "parse above int")), OutOfRange, "", "int32 above max");
    ExpectCode(FromJson<std::uint8_t>(MustParse("256", "parse 256")), OutOfRange, "", "uint8 above max");
    ExpectCode(FromJson<std::uint8_t>(MustParse("-1", "parse negative")), OutOfRange, "", "uint8 rejects negative");
    Expect(FromJson<std::uint8_t>(MustParse("255", "parse 255")) == static_cast<std::uint8_t>(255), "uint8 max");
    Expect(FromJson<std::uint64_t>(MustParse("18446744073709551615", "parse max uint64")) ==
               std::numeric_limits<std::uint64_t>::max(),
           "uint64 max is accepted exactly");
    ExpectCode(FromJson<std::int64_t>(MustParse("9223372036854775808", "parse above int64")), OutOfRange, "",
               "signed int64 rejects values above its maximum");
    ExpectCode(FromJson<int>(MustParse("1.5", "parse fraction")), TypeMismatch, "", "integer rejects a fraction");
    ExpectCode(FromJson<int>(MustParse("1.0", "parse one point zero")), TypeMismatch, "", "integer rejects a floating token");
    ExpectCode(FromJson<int>(MustParse("1e2", "parse exponent")), TypeMismatch, "", "integer rejects an exponent token");
    ExpectCode(FromJson<int>(MustParse("true", "parse bool for int")), TypeMismatch, "", "integer rejects bool");
    Expect(FromJson<double>(MustParse("1", "parse integral double")) == 1.0, "exact integer accepted by double");
    ExpectCode(FromJson<double>(MustParse("9007199254740993", "parse inexact double")), OutOfRange, "",
               "inexact integer rejected by double");
    Expect(FromJson<float>(MustParse("16777216", "parse exact float")) == 16777216.f, "exact integer accepted by float");
    ExpectCode(FromJson<float>(MustParse("16777217", "parse inexact float")), OutOfRange, "",
               "inexact integer rejected by float");
    ExpectCode(ToJson(std::numeric_limits<double>::quiet_NaN()), NonFiniteNumber, "", "NaN cannot be serialized");
    ExpectCode(FromJson<double>(FJsonValue(std::numeric_limits<double>::infinity())), NonFiniteNumber, "",
               "infinity cannot be deserialized");

    Expect(FromJson<std::variant<int, std::string>>(MustParse("\"ab\"", "parse variant string")) ==
           std::variant<int, std::string>("ab"), "variant selects the string alternative");
    ExpectCode(FromJson<std::variant<int, double>>(MustParse("1", "parse ambiguous number")), AmbiguousVariant, "",
               "int and double share the number category");
    ExpectCode(FromJson<std::variant<std::string, FByteBuffer>>(MustParse("\"Zg==\"", "parse ambiguous text")),
               AmbiguousVariant, "", "string and byte buffer share the string category");
    ExpectCode(FromJson<std::set<int>>(MustParse("[1,1]", "parse duplicate set")), DuplicateItem, "/1", "set rejects duplicates");
    ExpectCode(FromJson<std::array<int, 2>>(MustParse("[1]", "parse short array")), OutOfRange, "", "array length is strict");

    ExpectCode(FromJson<std::map<LocalColor, int>>(MustParse(R"({"A":1})", "parse unregistered enum map")), UnknownType, "/A",
               "unregistered enum map key");

    FJsonSerializeOptions ShallowWrite;
    ShallowWrite.MaxDepth = -1;
    ExpectCode(ToJson(1, ShallowWrite), DepthExceeded, "", "scalar depth uses the supplied limit");

    AgentEngine::TypeRegistry Registry;
    if (!RegisterAgentJsonReflectionTestsTypes(Registry))
    {
        std::fprintf(stderr, "FAIL: reflection registration\n");
        return 2;
    }

    {
        auto Schema = BuildJsonSchema<Test::Point>();
        Expect(Schema && Schema->AsObject().at("$ref").AsString() == "#/$defs/Test::Point", "point schema uses a definition");
        const auto& Definition = Schema->AsObject().at("$defs").AsObject().at("Test::Point").AsObject();
        const auto& Axis = Definition.at("properties").AsObject().at("X").AsObject();
        Expect(Axis.at("description").AsString() == "横坐标。", "field description is copied into the schema");
        Expect(Axis.at("type").AsString() == "integer", "point field stays an integer");
        Expect(Definition.at("additionalProperties").AsBoolean() == false, "object schema rejects unknown fields");
    }
    {
        auto Schema = BuildJsonSchema<std::uint64_t>();
        Expect(Schema && Schema->AsObject().at("maximum").IsUnsignedInteger() &&
               Schema->AsObject().at("maximum").AsUnsignedInteger() == std::numeric_limits<std::uint64_t>::max(),
               "uint64 schema keeps its exact maximum");
    }
    {
        auto Missing = FromJson<Test::Point>(MustParse(R"({"X":1})", "parse missing point"));
        ExpectCode(Missing, MissingField, "/Y", "missing non-optional field");
        FJsonDeserializeOptions Partial;
        Partial.bRequireNonOptionalFields = false;
        auto Kept = FromJson<Test::Point>(MustParse(R"({"X":4})", "parse partial point"), Partial);
        Expect(Kept && Kept->X == 4 && Kept->Y == 0, "relaxed missing fields keep the default");
        auto Extra = FromJson<Test::Point>(MustParse(R"({"X":1,"Y":2,"Z":3})", "parse extra point"));
        ExpectCode(Extra, UnknownField, "/Z", "unknown field is rejected");
        FJsonDeserializeOptions Loose;
        Loose.bAllowUnknownFields = true;
        auto Allowed = FromJson<Test::Point>(MustParse(R"({"X":1,"Y":2,"Z":3})", "parse loose point"), Loose);
        Expect(Allowed && Allowed->X == 1 && Allowed->Y == 2, "unknown fields can be ignored");
        Test::Point Original{9, 8};
        Test::Point Copy = Original;
        auto Status = FromJsonInto(Copy, MustParse(R"({"X":1.5,"Y":2})", "parse dirty point"));
        ExpectCode(Status, TypeMismatch, "/X", "fraction does not assign an integer field");
        Expect(Copy == Original, "failed FromJsonInto does not modify the target");
        Expect(FromJsonInto(Copy, MustParse(R"({"X":1,"Y":2})", "parse clean point")).has_value() && Copy == Test::Point{1, 2},
               "successful FromJsonInto replaces the target");
        FJsonSerializeOptions Shallow;
        Shallow.MaxDepth = 0;
        ExpectCode(ToJson(Test::Point{1, 2}, Shallow), DepthExceeded, "/X", "field depth is counted from the object");
    }

    {
        Test::ScalarBag Bag;
        Bag.Flag = true;
        Bag.Whole = -3;
        Bag.Ratio = 1.5;
        Bag.Name = "wall";
        Bag.Kind = Test::Color::Blue;
        Bag.Bytes = FByteBuffer{std::byte{'f'}};
        Bag.Numbers = {1, 2};
        Bag.Pair = {4, 5};
        Bag.Unique = {7};
        Bag.ByName.emplace("a/b", 9);
        Bag.ByColor.emplace(Test::Color::Green, 6);
        Bag.Choice = std::string("pick");
        Bag.Nested = {2, 3};
        auto Encoded = ToJson(Bag);
        Expect(Encoded.has_value(), "scalar bag serializes");
        if (Encoded)
        {
            Expect(Encoded->AsObject().find("Maybe") == Encoded->AsObject().end(), "empty optional is omitted");
            Expect(Encoded->AsObject().at("Bytes").AsString() == "Zg==", "byte buffer field uses base64");
            FJsonSerializeOptions KeepNull;
            KeepNull.bOmitEmptyOptional = false;
            auto WithNull = ToJson(Bag, KeepNull);
            Expect(WithNull && WithNull->AsObject().at("Maybe").IsNull(), "optional null can be retained");
            auto Decoded = FromJson<Test::ScalarBag>(*Encoded);
            Expect(Decoded && *Decoded == Bag, "scalar bag round-trips");
        }
        ExpectCode(FromJson<Test::ScalarBag>(MustParse(R"({"Unique":[1,1]})", "parse bag duplicate")), DuplicateItem, "/Unique/1",
                   "duplicate set item reports its index");
        ExpectCode(FromJson<Test::ScalarBag>(MustParse(R"({"Pair":[1]})", "parse bag array")), OutOfRange, "/Pair",
                   "reflected array length is strict");
        ExpectCode(FromJson<Test::ScalarBag>(MustParse(R"({"ByName":{"a/b":true}})", "parse pointer")), TypeMismatch, "/ByName/a~1b",
                   "map keys are escaped in JSON Pointer");
        ExpectCode(FromJson<Test::ScalarBag>(MustParse(R"({"Kind":"Purple"})", "parse bad enum")), InvalidEnum, "/Kind",
                   "unknown enumerator is rejected");
        ExpectCode(FromJson<Test::ScalarBag>(MustParse(R"({"Bytes":"Zh=="})", "parse bad base64")), InvalidBase64, "/Bytes",
                   "invalid base64 field");
        ExpectCode(FromJson<Test::ScalarBag>(MustParse(R"({"Whole":1.25})", "parse bag fraction")), TypeMismatch, "/Whole",
                   "reflected integer rejects a fraction");
    }

    {
        Test::BadMap Values;
        Values.Values.emplace(1, 2);
        ExpectCode(ToJson(Values), UnsupportedMapKey, "/Values", "integer map keys cannot be serialized");
        ExpectCode(FromJson<Test::BadMap>(MustParse(R"({"Values":{"1":2}})", "parse bad map")), UnsupportedMapKey, "/Values",
                   "integer map keys cannot be deserialized");
        ExpectCode(BuildJsonSchema<Test::BadMap>(), UnsupportedMapKey, "", "illegal map key has no schema");
    }

    {
        Test::Node Root;
        Root.Name = "root";
        Root.Children.push_back(Test::Node{"child", {}});
        auto Encoded = ToJson(Root);
        Expect(Encoded.has_value(), "recursive node serializes");
        if (Encoded)
        {
            auto Decoded = FromJson<Test::Node>(*Encoded);
            Expect(Decoded && *Decoded == Root, "recursive node round-trips");
        }
        FJsonSerializeOptions Shallow;
        Shallow.MaxDepth = 1;
        ExpectCode(ToJson(Root, Shallow), DepthExceeded, "/Children/0", "nested object exceeds MaxDepth");
        auto Schema = BuildJsonSchema<Test::Node>();
        Expect(Schema && Schema->AsObject().at("$ref").AsString() == "#/$defs/Test::Node", "cycle root is a $ref");
        const auto& Children = Schema->AsObject().at("$defs").AsObject().at("Test::Node").AsObject()
                                   .at("properties").AsObject().at("Children").AsObject();
        Expect(Children.at("items").AsObject().at("$ref").AsString() == "#/$defs/Test::Node", "cycle uses one definition");
        auto DynamicSchema = BuildJsonSchema(Registry, "Test::Node");
        Expect(DynamicSchema && DynamicSchema->AsObject().at("$ref").AsString() == "#/$defs/Test::Node",
               "dynamic schema uses the same cycle representation");
    }

    {
        Test::Circle Circle;
        Circle.Label = "ring";
        Circle.Radius = 3;
        Circle.Shared = 8;
        static_cast<Test::BaseShape&>(Circle).Shared = 1;
        auto Encoded = ToJson(Circle);
        Expect(Encoded && Encoded->AsObject().at("Label").AsString() == "ring" &&
               Encoded->AsObject().at("Shared").AsInteger() == 8 && Encoded->AsObject().size() == 3,
               "derived field hides the base field of the same name");
        auto Created = FromJson(Registry, "Test::Circle", MustParse(R"({"Label":"ring","Radius":3,"Shared":8})", "parse circle"));
        Expect(Created.has_value(), "dynamic circle deserializes");
        if (Created)
        {
            const Test::Circle* Value = Created->Get<Test::Circle>();
            Expect(Value && Value->Label == "ring" && Value->Radius == 3 && Value->Shared == 8 &&
                   static_cast<const Test::BaseShape&>(*Value).Shared == 1,
                   "base fields are filled and hidden fields stay on the derived object");
        }
        auto Unknown = FromJson(Registry, "Test::Circle", MustParse(R"({"Label":"a","Radius":1,"Shared":2,"Extra":true})", "parse extra circle"));
        ExpectCode(Unknown, UnknownField, "/Extra", "dynamic object rejects unknown fields");
        Expect(!Unknown.has_value(), "failed dynamic deserialization returns no object");
        FJsonDeserializeOptions Loose;
        Loose.bAllowUnknownFields = true;
        auto Allowed = FromJson(Registry, "Test::Circle",
                                MustParse(R"({"Label":"a","Radius":1,"Shared":2,"Extra":true})", "parse loose circle"), Loose);
        Expect(Allowed && Allowed->Get<Test::Circle>() && Allowed->Get<Test::Circle>()->Radius == 1, "dynamic unknown fields can be ignored");
    }

    {
        struct SnapshotDerived : Test::BaseShape {};
        const auto* RegisteredBase = Registry.Find("Test::BaseShape");
        Expect(RegisteredBase != nullptr, "base description is registered");
        if (RegisteredBase)
        {
            ReplacementBase = *RegisteredBase;
            TypeInfo OldBase = *RegisteredBase;
            for (PropertyInfo& Property : OldBase.Properties)
            {
                if (Property.Name == "Label")
                    Property.JsonCodec = &SnapshotSwapCodec;
            }
            {
                TypeRegistry PublishedOld;
                Expect(bool(PublishedOld.Add(std::move(OldBase))), "temporary base snapshot publishes");
            }
            TypeRegistry DerivedRegistry;
            TypeInfo Derived;
            Derived.Name = "Test::SnapshotDerived";
            Derived.Kind = TypeKind::Class;
            Derived.NativeType = typeid(SnapshotDerived);
            Derived.Bases.push_back(BaseInfo{"Test::BaseShape", [](const ObjectView& View)
            {
                const auto* Value = static_cast<const SnapshotDerived*>(View.Address());
                return TypeRegistry::MakeView(static_cast<const Test::BaseShape*>(Value),
                                              typeid(Test::BaseShape), false);
            }});
            Expect(bool(DerivedRegistry.Add(std::move(Derived))), "derived snapshot test type registers");
            SnapshotDerived Value;
            Value.Label = "label";
            Value.Shared = 7;
            auto Encoded = ToJson(DerivedRegistry, Value);
            Expect(Encoded && Encoded->AsObject().at("Label").AsString() == "label" &&
                   Encoded->AsObject().at("Shared").AsInteger() == 7,
                   "merged base fields keep their snapshot alive during serialization");
        }
    }

    {
        const auto* RegisteredBase = Registry.Find("Test::VirtualBase");
        Expect(RegisteredBase != nullptr, "virtual base description is registered");
        if (RegisteredBase)
        {
            ReplacementVirtualBase = *RegisteredBase;
            TypeRegistry DerivedRegistry;

            TypeInfo BranchA;
            BranchA.Name = "Test::VirtualBranchA";
            BranchA.Kind = TypeKind::Class;
            BranchA.NativeType = typeid(VirtualBranchA);
            BranchA.Bases.push_back(BaseInfo{"Test::VirtualBase", &UpcastVirtualBranchA, true});
            Expect(bool(DerivedRegistry.Add(std::move(BranchA))), "virtual branch A registers");

            TypeInfo BranchB;
            BranchB.Name = "Test::VirtualBranchB";
            BranchB.Kind = TypeKind::Class;
            BranchB.NativeType = typeid(VirtualBranchB);
            BranchB.Bases.push_back(BaseInfo{"Test::VirtualBase", &UpcastVirtualBranchB, true});
            Expect(bool(DerivedRegistry.Add(std::move(BranchB))), "virtual branch B registers");

            TypeInfo Diamond;
            Diamond.Name = "Test::VirtualDiamond";
            Diamond.Kind = TypeKind::Class;
            Diamond.NativeType = typeid(VirtualDiamond);
            Diamond.Bases.push_back(BaseInfo{"Test::VirtualBranchA", &UpcastVirtualBranchAFromDiamond, false});
            Diamond.Bases.push_back(BaseInfo{"Test::VirtualBranchB", &UpcastVirtualBranchBFromDiamond, false});
            Expect(bool(DerivedRegistry.Add(std::move(Diamond))), "virtual diamond registers");

            VirtualDiamond Value;
            Value.Value = 7;
            bPublishVirtualBaseOnUpcast = true;
            auto Encoded = ToJson(DerivedRegistry, Value);
            PublishJsonType(*RegisteredBase);
            Expect(Encoded && Encoded->AsObject().at("Value").AsInteger() == 7,
                   "virtual base reuses one metadata snapshot across diamond paths");
            auto DiamondSchema = BuildJsonSchema(DerivedRegistry, "Test::VirtualDiamond");
            Expect(DiamondSchema.has_value(), "virtual diamond schema merges the shared virtual field");
        }
    }

    {
        Test::LeafLayer Leaf;
        auto Property = Registry.GetProperty(Leaf, "Value");
        const int* Seen = Property ? std::any_cast<int>(&*Property) : nullptr;
        Expect(Seen && *Seen == 2, "GetProperty resolves the middle field that hides the base");
        auto Encoded = ToJson(Leaf);
        Expect(Encoded && Encoded->AsObject().size() == 3 && Encoded->AsObject().at("Value").AsInteger() == 2 &&
                   Encoded->AsObject().at("BaseOnly").AsInteger() == 10 && Encoded->AsObject().at("LeafOnly").AsInteger() == 3,
               "three-level hiding keeps the middle value and unhidden base fields");
        auto Decoded = FromJson<Test::LeafLayer>(MustParse(R"({"BaseOnly":11,"LeafOnly":5,"Value":4})", "parse leaf"));
        Expect(Decoded && Decoded->Value == 4 && Decoded->BaseOnly == 11 && Decoded->LeafOnly == 5 &&
                   static_cast<const Test::GrandBase&>(*Decoded).Value == 1,
               "deserialization writes the visible field and leaves the hidden base field unchanged");
        auto Schema = BuildJsonSchema<Test::LeafLayer>();
        auto DynamicSchema = BuildJsonSchema(Registry, "Test::LeafLayer");
        const auto LeafProperties = [](const FJsonValue& Value) -> const FJsonValue::Object*
        {
            if (!Value.IsObject() || !Value.AsObject().contains("$defs"))
                return nullptr;
            const auto& Definitions = Value.AsObject().at("$defs").AsObject();
            auto It = Definitions.find("Test::LeafLayer");
            if (It == Definitions.end() || !It->second.IsObject())
                return nullptr;
            auto Properties = It->second.AsObject().find("properties");
            if (Properties == It->second.AsObject().end() || !Properties->second.IsObject())
                return nullptr;
            return &Properties->second.AsObject();
        };
        const FJsonValue::Object* SchemaProperties = Schema ? LeafProperties(*Schema) : nullptr;
        const FJsonValue::Object* DynamicProperties = DynamicSchema ? LeafProperties(*DynamicSchema) : nullptr;
        Expect(SchemaProperties && SchemaProperties->size() == 3 && SchemaProperties->contains("BaseOnly") &&
                   SchemaProperties->contains("LeafOnly") && SchemaProperties->contains("Value"),
               "leaf schema applies hiding before merging inherited fields");
        Expect(DynamicProperties && DynamicProperties->size() == 3 && DynamicProperties->contains("BaseOnly") &&
                   DynamicProperties->contains("LeafOnly") && DynamicProperties->contains("Value"),
               "dynamic leaf schema applies the same hiding rule");
    }

    {
        struct ManualBase
        {
            int Value = 1;
        };
        struct BranchA : ManualBase
        {
        };
        struct BranchB : ManualBase
        {
        };
        struct NvDiamond : BranchA, BranchB
        {
        };
        struct HiddenDiamond : BranchA, BranchB
        {
            int Value = 9;
        };
        struct PlainBranch : Test::GrandBase
        {
        };
        struct Fork : PlainBranch, Test::MiddleLayer
        {
        };

        TypeRegistry DiamondRegistry;
        TypeInfo Base;
        Base.Name = "Test::ManualBase";
        Base.Kind = TypeKind::Struct;
        Base.NativeType = typeid(ManualBase);
        auto BaseValue = BindProperty<ManualBase, &ManualBase::Value>("Value", "int");
        BaseValue.JsonCodec = Detail::JsonPropertyCodec<int>();
        Base.Properties.push_back(std::move(BaseValue));
        Expect(bool(DiamondRegistry.Add(std::move(Base))), "manual base registers");

        TypeInfo BranchAInfo;
        BranchAInfo.Name = "Test::NvBranchA";
        BranchAInfo.Kind = TypeKind::Struct;
        BranchAInfo.NativeType = typeid(BranchA);
        BranchAInfo.Bases.push_back(BaseInfo{"Test::ManualBase", [](const ObjectView& View)
        {
            const auto* Value = static_cast<const BranchA*>(View.Address());
            return TypeRegistry::MakeView(static_cast<const ManualBase*>(Value), typeid(ManualBase), false);
        }});
        Expect(bool(DiamondRegistry.Add(std::move(BranchAInfo))), "non-virtual branch A registers");

        TypeInfo BranchBInfo;
        BranchBInfo.Name = "Test::NvBranchB";
        BranchBInfo.Kind = TypeKind::Struct;
        BranchBInfo.NativeType = typeid(BranchB);
        BranchBInfo.Bases.push_back(BaseInfo{"Test::ManualBase", [](const ObjectView& View)
        {
            const auto* Value = static_cast<const BranchB*>(View.Address());
            return TypeRegistry::MakeView(static_cast<const ManualBase*>(Value), typeid(ManualBase), false);
        }});
        Expect(bool(DiamondRegistry.Add(std::move(BranchBInfo))), "non-virtual branch B registers");

        TypeInfo DiamondInfo;
        DiamondInfo.Name = "Test::NvDiamond";
        DiamondInfo.Kind = TypeKind::Struct;
        DiamondInfo.NativeType = typeid(NvDiamond);
        DiamondInfo.Bases.push_back(BaseInfo{"Test::NvBranchA", [](const ObjectView& View)
        {
            const auto* Value = static_cast<const NvDiamond*>(View.Address());
            return TypeRegistry::MakeView(static_cast<const BranchA*>(Value), typeid(BranchA), false);
        }});
        DiamondInfo.Bases.push_back(BaseInfo{"Test::NvBranchB", [](const ObjectView& View)
        {
            const auto* Value = static_cast<const NvDiamond*>(View.Address());
            return TypeRegistry::MakeView(static_cast<const BranchB*>(Value), typeid(BranchB), false);
        }});
        Expect(bool(DiamondRegistry.Add(std::move(DiamondInfo))), "non-virtual diamond registers");
        ExpectCode(ToJson(DiamondRegistry, NvDiamond{}), TypeMismatch, "", "non-virtual diamond value is ambiguous");
        ExpectCode(BuildJsonSchema(DiamondRegistry, "Test::NvDiamond"), TypeMismatch, "",
                   "non-virtual diamond schema is ambiguous");

        TypeRegistry HiddenRegistry;
        Expect(bool(HiddenRegistry.MergeFrom(DiamondRegistry)), "hidden diamond reuses the manual bases");
        TypeInfo HiddenInfo;
        HiddenInfo.Name = "Test::HiddenDiamond";
        HiddenInfo.Kind = TypeKind::Struct;
        HiddenInfo.NativeType = typeid(HiddenDiamond);
        HiddenInfo.Bases.push_back(BaseInfo{"Test::NvBranchA", [](const ObjectView& View)
        {
            const auto* Value = static_cast<const HiddenDiamond*>(View.Address());
            return TypeRegistry::MakeView(static_cast<const BranchA*>(Value), typeid(BranchA), false);
        }});
        HiddenInfo.Bases.push_back(BaseInfo{"Test::NvBranchB", [](const ObjectView& View)
        {
            const auto* Value = static_cast<const HiddenDiamond*>(View.Address());
            return TypeRegistry::MakeView(static_cast<const BranchB*>(Value), typeid(BranchB), false);
        }});
        auto HiddenValue = BindProperty<HiddenDiamond, &HiddenDiamond::Value>("Value", "int");
        HiddenValue.JsonCodec = Detail::JsonPropertyCodec<int>();
        HiddenInfo.Properties.push_back(std::move(HiddenValue));
        Expect(bool(HiddenRegistry.Add(std::move(HiddenInfo))), "hiding diamond registers");
        auto Hidden = ToJson(HiddenRegistry, HiddenDiamond{});
        Expect(Hidden && Hidden->AsObject().size() == 1 && Hidden->AsObject().at("Value").AsInteger() == 9,
               "a leaf field hides both non-virtual copies");
        auto HiddenSchema = BuildJsonSchema(HiddenRegistry, "Test::HiddenDiamond");
        Expect(HiddenSchema && HiddenSchema->AsObject().at("$defs").AsObject().at("Test::HiddenDiamond").AsObject()
                                    .at("properties").AsObject().size() == 1,
               "hiding diamond schema keeps the leaf field");

        TypeRegistry ForkRegistry;
        Expect(bool(ForkRegistry.MergeFrom(Registry)), "fork registry copies reflected bases");
        TypeInfo PlainInfo;
        PlainInfo.Name = "Test::PlainBranch";
        PlainInfo.Kind = TypeKind::Struct;
        PlainInfo.NativeType = typeid(PlainBranch);
        PlainInfo.Bases.push_back(BaseInfo{"Test::GrandBase", [](const ObjectView& View)
        {
            const auto* Value = static_cast<const PlainBranch*>(View.Address());
            return TypeRegistry::MakeView(static_cast<const Test::GrandBase*>(Value), typeid(Test::GrandBase), false);
        }});
        Expect(bool(ForkRegistry.Add(std::move(PlainInfo))), "plain sibling registers");
        TypeInfo ForkInfo;
        ForkInfo.Name = "Test::Fork";
        ForkInfo.Kind = TypeKind::Struct;
        ForkInfo.NativeType = typeid(Fork);
        ForkInfo.Bases.push_back(BaseInfo{"Test::PlainBranch", [](const ObjectView& View)
        {
            const auto* Value = static_cast<const Fork*>(View.Address());
            return TypeRegistry::MakeView(static_cast<const PlainBranch*>(Value), typeid(PlainBranch), false);
        }});
        ForkInfo.Bases.push_back(BaseInfo{"Test::MiddleLayer", [](const ObjectView& View)
        {
            const auto* Value = static_cast<const Fork*>(View.Address());
            return TypeRegistry::MakeView(static_cast<const Test::MiddleLayer*>(Value), typeid(Test::MiddleLayer), false);
        }});
        Expect(bool(ForkRegistry.Add(std::move(ForkInfo))), "mixed hiding fork registers");
        ExpectCode(ToJson(ForkRegistry, Fork{}), TypeMismatch, "",
                   "a hidden field stays ambiguous beside an unhidden sibling");
        ExpectCode(BuildJsonSchema(ForkRegistry, "Test::Fork"), TypeMismatch, "",
                   "mixed hiding fork schema is ambiguous");
    }

    ExpectCode(FromJson<Test::Locked>(MustParse(R"({"Value":1})", "parse locked")), NotConstructible, "",
               "type without a default constructor is rejected");
    ExpectCode(FromJson(Registry, "Test::Locked", MustParse(R"({"Value":1})", "parse dynamic locked")), NotConstructible, "",
               "dynamic JSON requires a zero-argument constructor");
    ExpectCode(FromJson(Registry, "Test::Missing", FJsonValue::Object{}), UnknownType, "", "unknown dynamic type");

    {
        Test::Sequences Values;
        Values.Queue.emplace_back("next");
        Values.History.push_back(5);
        Values.Tags.insert(7);
        Values.Index.emplace("k", 1);
        Values.Flags = {true, false};
        Values.Raw = {std::byte{0}, std::byte{255}};
        auto Encoded = ToJson(Values);
        auto Decoded = Encoded ? FromJson<Test::Sequences>(*Encoded) : std::unexpected(FJsonError{});
        Expect(Decoded && *Decoded == Values, "sequence containers and raw bytes round-trip");
    }

    {
        struct NonAssignable
        {
            const int Value = 1;
        };
        struct NonMovable
        {
            std::atomic<int> Value{1};
        };
        NonAssignable Target;
        FJsonValue Empty = MustParse("{}", "parse empty object");
        auto Assign = AgentEngine::Detail::JsonPropertyCodec<NonAssignable>()->FromJson(
            &Target, nullptr, Empty, {}, "");
        ExpectCode(Assign, UnsupportedType, "", "non-move-assignable property is rejected");
        auto Read = AgentEngine::FromJson<NonMovable>(Empty);
        ExpectCode(Read, NotConstructible, "", "non-move-constructible type is rejected");
    }

    return Failures == 0 ? 0 : 1;
}
