#include "Json.h"
#include "Types.h"

#include <algorithm>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <utility>

namespace AgentEngine
{
    namespace
    {
        struct FPublishedTypes
        {
            std::shared_mutex Mutex;
            std::map<std::type_index, std::shared_ptr<const TypeInfo>> ByType;
            std::map<std::string, std::type_index, std::less<>> ByName;
        };

        FPublishedTypes& PublishedTypes()
        {
            static FPublishedTypes Types;
            return Types;
        }

        std::shared_ptr<const TypeInfo> FindPublished(std::type_index Type)
        {
            auto& Table = PublishedTypes();
            std::shared_lock Lock(Table.Mutex);
            auto It = Table.ByType.find(Type);
            return It == Table.ByType.end() ? nullptr : It->second;
        }

        std::shared_ptr<const TypeInfo> FindPublished(std::string_view Name)
        {
            auto& Table = PublishedTypes();
            std::shared_lock Lock(Table.Mutex);
            auto NameIt = Table.ByName.find(Name);
            if (NameIt == Table.ByName.end())
                return nullptr;
            auto It = Table.ByType.find(NameIt->second);
            return It == Table.ByType.end() ? nullptr : It->second;
        }

        std::shared_ptr<const TypeInfo> BorrowType(const TypeInfo* Type)
        {
            return std::shared_ptr<const TypeInfo>(Type, [](const TypeInfo*) {});
        }

        std::shared_ptr<const TypeInfo> FindType(const TypeRegistry* Registry, std::string_view Name)
        {
            if (Registry)
            {
                if (const TypeInfo* Found = Registry->Find(Name))
                    return BorrowType(Found);
            }
            return FindPublished(Name);
        }

        std::shared_ptr<const TypeInfo> FindType(const TypeRegistry* Registry, std::type_index Type)
        {
            if (Registry)
            {
                if (const TypeInfo* Found = Registry->Find(Type))
                    return BorrowType(Found);
            }
            return FindPublished(Type);
        }

        FJsonError MapReflection(ReflectionError Error, std::string_view Path)
        {
            switch (Error)
            {
            case ReflectionError::UnknownType:
                return Detail::MakeJsonError(EJsonErrorCode::UnknownType, Path, "reflected type is not registered");
            case ReflectionError::TypeMismatch:
                return Detail::MakeJsonError(EJsonErrorCode::TypeMismatch, Path, "JSON type does not match the target");
            case ReflectionError::OutOfRange:
                return Detail::MakeJsonError(EJsonErrorCode::OutOfRange, Path, "value is outside the representable range");
            case ReflectionError::NotConstructible:
            case ReflectionError::AllocationFailed:
                return Detail::MakeJsonError(EJsonErrorCode::NotConstructible, Path, "type cannot be default constructed");
            case ReflectionError::UnknownEnumName:
            case ReflectionError::UnknownEnumValue:
                return Detail::MakeJsonError(EJsonErrorCode::InvalidEnum, Path, "unknown enumeration name");
            default:
                return Detail::MakeJsonError(EJsonErrorCode::UnsupportedType, Path, "type has no JSON conversion");
            }
        }

        struct FMergedField
        {
            std::shared_ptr<const TypeInfo> Owner;
            const PropertyInfo* Property = nullptr;
            ObjectView View;
            std::size_t SubobjectId = 0;
        };

        std::expected<std::vector<FMergedField>, FJsonError> MergeFields(const TypeRegistry* Registry, const TypeInfo& Type,
                                                                         const ObjectView& View, bool bNeedView,
                                                                         std::string_view Path)
        {
            using FCandidateMap = std::map<std::string, std::vector<FMergedField>, std::less<>>;
            std::map<std::string, std::shared_ptr<const TypeInfo>, std::less<>> ResolvedBases;
            std::size_t NextSubobjectId = 1;
            std::map<std::type_index, std::size_t> VirtualSubobjects;
            std::map<std::pair<std::size_t, std::size_t>, std::size_t> NonVirtualSubobjects;

            auto ResolveBase = [&](std::string_view Name) -> std::shared_ptr<const TypeInfo>
            {
                auto Existing = ResolvedBases.find(Name);
                if (Existing != ResolvedBases.end())
                    return Existing->second;
                auto Found = FindType(Registry, Name);
                if (Found)
                    ResolvedBases.emplace(std::string(Name), Found);
                return Found;
            };

            auto SameCandidate = [&](const FMergedField& Left, const FMergedField& Right)
            {
                if (Left.Property != Right.Property)
                    return false;
                return bNeedView ? Left.View.Address() == Right.View.Address() : Left.SubobjectId == Right.SubobjectId;
            };

            auto ChildSubobjectId = [&](std::size_t CurrentSubobjectId, std::size_t BaseIndex, const BaseInfo& Base,
                                        const TypeInfo& Parent) -> std::size_t
            {
                if (Base.bVirtualBase)
                {
                    auto [It, Inserted] = VirtualSubobjects.try_emplace(Parent.NativeType, NextSubobjectId);
                    if (Inserted)
                        ++NextSubobjectId;
                    return It->second;
                }
                auto [It, Inserted] = NonVirtualSubobjects.try_emplace({CurrentSubobjectId, BaseIndex}, NextSubobjectId);
                if (Inserted)
                    ++NextSubobjectId;
                return It->second;
            };

            // 每条继承路径先应用本层字段隐藏，再与兄弟路径合并。同名且不同子对象的字段仍是歧义。
            auto CollectFields = [&](auto& Self, const TypeInfo& Current, const std::shared_ptr<const TypeInfo>& OwnerSnapshot,
                                     const ObjectView& CurrentView,
                                     std::size_t CurrentSubobjectId) -> std::expected<FCandidateMap, FJsonError>
            {
                FCandidateMap Local;
                for (std::size_t BaseIndex = 0; BaseIndex < Current.Bases.size(); ++BaseIndex)
                {
                    const BaseInfo& Base = Current.Bases[BaseIndex];
                    auto Parent = ResolveBase(Base.Name);
                    if (!Parent)
                        return std::unexpected(Detail::MakeJsonError(EJsonErrorCode::UnknownType, Path,
                                                                     "reflected base is not registered"));
                    ObjectView ParentView = TypeRegistry::EmptyView();
                    if (bNeedView && CurrentView.Address())
                    {
                        ParentView = Base.Upcast(CurrentView);
                        if (!ParentView.Address())
                            return std::unexpected(Detail::MakeJsonError(EJsonErrorCode::TypeMismatch, Path,
                                                                         "base object is unavailable"));
                    }
                    auto Inherited = Self(Self, *Parent, Parent, ParentView,
                                          ChildSubobjectId(CurrentSubobjectId, BaseIndex, Base, *Parent));
                    if (!Inherited)
                        return std::unexpected(Inherited.error());
                    for (auto& [Name, Fields] : *Inherited)
                    {
                        auto& LocalFields = Local[Name];
                        for (FMergedField& Field : Fields)
                        {
                            const bool bDuplicate = std::any_of(LocalFields.begin(), LocalFields.end(),
                                                                [&](const FMergedField& Existing)
                                                                { return SameCandidate(Existing, Field); });
                            if (!bDuplicate)
                                LocalFields.push_back(std::move(Field));
                        }
                    }
                }
                for (const PropertyInfo& Property : Current.Properties)
                {
                    if (Property.bStatic)
                        continue;
                    Local[Property.Name].assign(1, FMergedField{OwnerSnapshot, &Property, CurrentView, CurrentSubobjectId});
                }
                return Local;
            };

            auto Collected = CollectFields(CollectFields, Type, {}, View, 0);
            if (!Collected)
                return std::unexpected(Collected.error());

            std::vector<FMergedField> Result;
            Result.reserve(Collected->size());
            for (auto& [Name, List] : *Collected)
            {
                (void)Name;
                if (List.empty())
                    continue;
                if (List.size() > 1)
                    return std::unexpected(Detail::MakeJsonError(EJsonErrorCode::TypeMismatch, Path,
                                                                 "ambiguous property"));
                Result.push_back(std::move(List.front()));
            }
            return Result;
        }

        std::expected<FJsonValue, FJsonError> WriteObject(const TypeRegistry* Registry, const TypeInfo& Type,
                                                          const ObjectView& View, const FJsonSerializeOptions& Options,
                                                          std::string_view Path, int Depth)
        {
            if (Depth > Options.MaxDepth)
                return Detail::DepthError(Path);
            auto Fields = MergeFields(Registry, Type, View, true, Path);
            if (!Fields)
                return std::unexpected(Fields.error());

            FJsonValue::Object Object;
            for (const FMergedField& Field : *Fields)
            {
                const PropertyInfo& Property = *Field.Property;
                const std::string FieldPath = Detail::JsonPointer(Path, Property.Name);
                if (!Property.JsonCodec || !Property.JsonCodec->AnyToJson)
                    return std::unexpected(Detail::MakeJsonError(EJsonErrorCode::UnsupportedType, FieldPath,
                                                                 "type has no JSON conversion"));
                auto Stored = Property.Read(Field.View);
                if (!Stored)
                    return std::unexpected(MapReflection(Stored.error(), FieldPath));
                if (Options.bOmitEmptyOptional && Property.JsonCodec->IsEmptyOptional &&
                    Property.JsonCodec->IsEmptyOptional(*Stored))
                    continue;
                auto Encoded = Property.JsonCodec->AnyToJson(*Stored, Registry, Options, FieldPath, Depth + 1);
                if (!Encoded)
                    return std::unexpected(Encoded.error());
                Object.emplace(Property.Name, std::move(*Encoded));
            }
            return FJsonValue(std::move(Object));
        }

        std::expected<void, FJsonError> ReadObject(const TypeRegistry* Registry, const TypeInfo& Type,
                                                   const ObjectView& View, const FJsonValue& Value,
                                                   const FJsonDeserializeOptions& Options, std::string_view Path,
                                                   int Depth)
        {
            if (Depth > Options.MaxDepth)
                return std::unexpected(Detail::DepthError(Path).error());
            if (!Value.IsObject())
                return std::unexpected(Detail::MakeJsonError(EJsonErrorCode::TypeMismatch, Path,
                                                             "JSON type does not match the target"));
            auto Fields = MergeFields(Registry, Type, View, true, Path);
            if (!Fields)
                return std::unexpected(Fields.error());

            const auto& Object = Value.AsObject();
            std::vector<std::string_view> Known;
            Known.reserve(Fields->size());
            for (const FMergedField& Field : *Fields)
            {
                const PropertyInfo& Property = *Field.Property;
                Known.emplace_back(Property.Name);
                auto It = Object.find(Property.Name);
                if (It == Object.end())
                    continue;
                const std::string FieldPath = Detail::JsonPointer(Path, Property.Name);
                if (Property.bReadOnly || !Property.Write)
                    continue;
                if (!Property.JsonCodec || !Property.JsonCodec->AnyFromJson)
                    return std::unexpected(Detail::MakeJsonError(EJsonErrorCode::UnsupportedType, FieldPath,
                                                                 "type has no JSON conversion"));
                auto Parsed = Property.JsonCodec->AnyFromJson(Registry, It->second, Options, FieldPath, Depth + 1);
                if (!Parsed)
                    return std::unexpected(Parsed.error());
                auto Wrote = Property.Write(Field.View, *Parsed);
                if (!Wrote)
                    return std::unexpected(MapReflection(Wrote.error(), FieldPath));
            }
            if (Options.bRequireNonOptionalFields)
            {
                for (const FMergedField& Field : *Fields)
                {
                    const PropertyInfo& Property = *Field.Property;
                    if (Property.bReadOnly || !Property.Write)
                        continue;
                    if (Object.find(Property.Name) != Object.end())
                        continue;
                    const bool bOptional = Property.JsonCodec && Property.JsonCodec->bOptional;
                    if (!bOptional)
                        return std::unexpected(Detail::MakeJsonError(EJsonErrorCode::MissingField,
                                                                     Detail::JsonPointer(Path, Property.Name),
                                                                     "missing required field"));
                }
            }

            if (!Options.bAllowUnknownFields)
            {
                for (const auto& [Name, Child] : Object)
                {
                    (void)Child;
                    const bool bKnown = std::find(Known.begin(), Known.end(), Name) != Known.end();
                    if (!bKnown)
                        return std::unexpected(Detail::MakeJsonError(EJsonErrorCode::UnknownField, Detail::JsonPointer(Path, Name),
                                                                     "unknown JSON field"));
                }
            }
            return {};
        }

        FJsonValue EnumSchema(const TypeInfo& Type)
        {
            FJsonValue::Array Names;
            Names.reserve(Type.EnumEntries.size());
            for (const EnumEntry& Entry : Type.EnumEntries)
                Names.emplace_back(Entry.Name);
            FJsonValue::Object Schema;
            Schema.emplace("enum", FJsonValue(std::move(Names)));
            Schema.emplace("type", FJsonValue("string"));
            return FJsonValue(std::move(Schema));
        }

        std::expected<FJsonValue, FJsonError> SchemaFromType(const TypeRegistry* Registry, const TypeInfo& Type)
        {
            Detail::FSchemaState* State = Detail::SchemaState();
            if (!State)
                return std::unexpected(Detail::MakeJsonError(EJsonErrorCode::UnsupportedType, "", "JSON schema builder is inactive"));
            if (Type.Kind == TypeKind::Enum)
                return EnumSchema(Type);

            const bool bOnStack = std::find(State->Stack.begin(), State->Stack.end(), Type.NativeType) != State->Stack.end();
            if (bOnStack || State->Defs.contains(Type.Name))
            {
                FJsonValue::Object Reference;
                Reference.emplace("$ref", FJsonValue(Detail::SchemaRef(Type.Name)));
                return FJsonValue(std::move(Reference));
            }

            State->Stack.push_back(Type.NativeType);
            struct FPopStack
            {
                Detail::FSchemaState* State;
                ~FPopStack()
                {
                    if (State && !State->Stack.empty())
                        State->Stack.pop_back();
                }
            } Pop{State};

            auto Fields = MergeFields(Registry, Type, TypeRegistry::EmptyView(), false, "");
            if (!Fields)
                return std::unexpected(Fields.error());

            FJsonValue::Object Properties;
            FJsonValue::Array Required;
            for (const FMergedField& Field : *Fields)
            {
                const PropertyInfo& Property = *Field.Property;
                const std::string FieldPath = Detail::JsonPointer("", Property.Name);
                if (!Property.JsonCodec || !Property.JsonCodec->BuildSchema)
                    return std::unexpected(Detail::MakeJsonError(EJsonErrorCode::UnsupportedType, FieldPath,
                                                                 "type has no JSON conversion"));
                FJsonValue FieldSchema = Property.JsonCodec->BuildSchema(Registry, FieldPath);
                if (State->Error)
                    return std::unexpected(*State->Error);
                if (!Property.Description.empty() && FieldSchema.IsObject())
                    FieldSchema.AsObject().emplace("description", FJsonValue(Property.Description));
                if (Property.bReadOnly && FieldSchema.IsObject())
                    FieldSchema.AsObject().emplace("readOnly", FJsonValue(true));
                if (!Property.JsonCodec->bOptional && !Property.bReadOnly)
                    Required.emplace_back(Property.Name);
                Properties.emplace(Property.Name, std::move(FieldSchema));
            }

            FJsonValue::Object Schema;
            Schema.emplace("additionalProperties", FJsonValue(false));
            Schema.emplace("properties", FJsonValue(std::move(Properties)));
            if (!Required.empty())
                Schema.emplace("required", FJsonValue(std::move(Required)));
            Schema.emplace("type", FJsonValue("object"));
            State->Defs.insert_or_assign(Type.Name, FJsonValue(std::move(Schema)));

            FJsonValue::Object Reference;
            Reference.emplace("$ref", FJsonValue(Detail::SchemaRef(Type.Name)));
            return FJsonValue(std::move(Reference));
        }

        bool CanDefaultConstruct(const TypeInfo& Type)
        {
            if (Type.DefaultConstruct)
                return true;
            return std::any_of(Type.Constructors.begin(), Type.Constructors.end(), [](const ConstructorInfo& Constructor)
            {
                return Constructor.RequiredArguments == 0;
            });
        }

        CreationResult ConstructDynamic(const TypeInfo& Type)
        {
            if (Type.DefaultConstruct)
                return Type.DefaultConstruct();
            for (const ConstructorInfo& Constructor : Type.Constructors)
            {
                if (Constructor.RequiredArguments == 0)
                    return Constructor.Create({});
            }
            return std::unexpected(ReflectionError::NotConstructible);
        }
    }

    void PublishJsonType(const TypeInfo& Type)
    {
        if (Type.NativeType == typeid(void))
            return;
        auto& Table = PublishedTypes();
        auto Copy = std::make_shared<const TypeInfo>(Type);
        std::unique_lock Lock(Table.Mutex);
        if (auto It = Table.ByType.find(Type.NativeType); It != Table.ByType.end())
        {
            if (It->second->Name != Type.Name)
                Table.ByName.erase(It->second->Name);
            It->second = Copy;
        }
        else
            Table.ByType.emplace(Type.NativeType, Copy);
        Table.ByName.insert_or_assign(Type.Name, Type.NativeType);
    }

    std::expected<FJsonValue, FJsonError> Detail::WriteJsonEnum(const TypeRegistry* Registry, const std::any& Value,
                                                                std::string_view Path)
    {
        auto Type = FindType(Registry, Value.type());
        if (!Type || Type->Kind != TypeKind::Enum)
            return std::unexpected(MakeJsonError(EJsonErrorCode::UnknownType, Path, "reflected type is not registered"));
        for (const EnumEntry& Entry : Type->EnumEntries)
        {
            if (Entry.Equals(Entry.Value, Value))
                return FJsonValue(Entry.Name);
        }
        return std::unexpected(MakeJsonError(EJsonErrorCode::InvalidEnum, Path, "unknown enumeration name"));
    }

    std::expected<std::any, FJsonError> Detail::ReadJsonEnum(const TypeRegistry* Registry, std::type_index Type,
                                                             const FJsonValue& Value, std::string_view Path)
    {
        if (!Value.IsString())
            return std::unexpected(MakeJsonError(EJsonErrorCode::TypeMismatch, Path, "JSON type does not match the target"));
        auto Info = FindType(Registry, Type);
        if (!Info || Info->Kind != TypeKind::Enum)
            return std::unexpected(MakeJsonError(EJsonErrorCode::UnknownType, Path, "reflected type is not registered"));
        for (const EnumEntry& Entry : Info->EnumEntries)
        {
            if (Entry.Name == Value.AsString())
                return Entry.Value;
        }
        return std::unexpected(MakeJsonError(EJsonErrorCode::InvalidEnum, Path, "unknown enumeration name"));
    }

    std::expected<FJsonValue, FJsonError> Detail::WriteJsonClass(const TypeRegistry* Registry, std::type_index Type,
                                                                 const void* Object, const FJsonSerializeOptions& Options,
                                                                 std::string_view Path, int Depth)
    {
        auto Info = FindType(Registry, Type);
        if (!Info)
            return std::unexpected(MakeJsonError(EJsonErrorCode::UnknownType, Path, "reflected type is not registered"));
        if (!Object)
            return std::unexpected(MakeJsonError(EJsonErrorCode::TypeMismatch, Path, "JSON type does not match the target"));
        return WriteObject(Registry, *Info, TypeRegistry::MakeView(Object, Type, false), Options, Path, Depth);
    }

    std::expected<void, FJsonError> Detail::ReadJsonClass(const TypeRegistry* Registry, std::type_index Type,
                                                          void* Object, const FJsonValue& Value,
                                                          const FJsonDeserializeOptions& Options, std::string_view Path,
                                                          int Depth)
    {
        auto Info = FindType(Registry, Type);
        if (!Info)
            return std::unexpected(MakeJsonError(EJsonErrorCode::UnknownType, Path, "reflected type is not registered"));
        if (!Object)
            return std::unexpected(MakeJsonError(EJsonErrorCode::TypeMismatch, Path, "JSON type does not match the target"));
        return ReadObject(Registry, *Info, TypeRegistry::MakeView(Object, Type, true), Value, Options, Path, Depth);
    }

    std::expected<FJsonValue, FJsonError> Detail::SchemaJsonClass(const TypeRegistry* Registry, std::type_index Type)
    {
        auto Info = FindType(Registry, Type);
        if (!Info)
            return std::unexpected(MakeJsonError(EJsonErrorCode::UnknownType, "", "reflected type is not registered"));
        return SchemaFromType(Registry, *Info);
    }

    std::expected<FJsonValue, FJsonError> Detail::SchemaJsonEnum(const TypeRegistry* Registry, std::type_index Type)
    {
        auto Info = FindType(Registry, Type);
        if (!Info || Info->Kind != TypeKind::Enum)
            return std::unexpected(MakeJsonError(EJsonErrorCode::UnknownType, "", "reflected type is not registered"));
        return EnumSchema(*Info);
    }

    std::expected<FJsonValue, FJsonError> ToJson(const TypeRegistry& Registry, const DynamicObject& Object,
                                                 const FJsonSerializeOptions& Options)
    {
        auto Seen = Registry.Inspect(Object);
        if (!Seen.Type || !Seen.View.Address())
            return std::unexpected(Detail::MakeJsonError(EJsonErrorCode::UnknownType, "", "dynamic object has no reflected type"));
        if (Seen.Type->Kind == TypeKind::Enum)
            return std::unexpected(Detail::MakeJsonError(EJsonErrorCode::UnsupportedType, "", "enumerations are JSON strings"));
        return WriteObject(&Registry, *Seen.Type, Seen.View, Options, "", 0);
    }

    std::expected<DynamicObject, FJsonError> FromJson(const TypeRegistry& Registry, std::string_view TypeName, const FJsonValue& Value,
                                                      const FJsonDeserializeOptions& Options)
    {
        const TypeInfo* Type = Registry.Find(TypeName);
        if (!Type)
            return std::unexpected(Detail::MakeJsonError(EJsonErrorCode::UnknownType, "", "reflected type is not registered"));
        if (!CanDefaultConstruct(*Type))
            return std::unexpected(Detail::MakeJsonError(EJsonErrorCode::NotConstructible, "", "type cannot be default constructed"));
        if (!Value.IsObject())
            return std::unexpected(Detail::MakeJsonError(EJsonErrorCode::TypeMismatch, "", "JSON type does not match the target"));

        CreationResult Created = ConstructDynamic(*Type);
        if (!Created)
            return std::unexpected(MapReflection(Created.error(), ""));
        auto Seen = Registry.Inspect(*Created);
        if (!Seen.Type || !Seen.View.Address())
            return std::unexpected(Detail::MakeJsonError(EJsonErrorCode::UnknownType, "", "dynamic object has no reflected type"));
        auto Status = ReadObject(&Registry, *Seen.Type, Seen.View, Value, Options, "", 0);
        if (!Status)
            return std::unexpected(Status.error());
        return std::move(*Created);
    }

    std::expected<FJsonValue, FJsonError> BuildJsonSchema(const TypeRegistry& Registry, std::string_view TypeName)
    {
        const TypeInfo* Type = Registry.Find(TypeName);
        if (!Type)
            return std::unexpected(Detail::MakeJsonError(EJsonErrorCode::UnknownType, "", "reflected type is not registered"));
        Detail::FSchemaGuard Guard;
        std::expected<FJsonValue, FJsonError> Schema = Type->Kind == TypeKind::Enum
                                                           ? std::expected<FJsonValue, FJsonError>(EnumSchema(*Type))
                                                           : SchemaFromType(&Registry, *Type);
        if (auto Error = Guard.Error())
            return std::unexpected(*Error);
        if (!Schema)
            return std::unexpected(Schema.error());
        Guard.Finish(*Schema);
        return std::move(*Schema);
    }
}
