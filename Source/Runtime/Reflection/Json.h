#pragma once

#include "../Core/Memory/ByteBuffer.h"
#include "../Core/Serialization/Base64.h"
#include "../Core/Serialization/Json.h"

#include <any>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <functional>
#include <limits>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <typeindex>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace AgentEngine
{
    class TypeRegistry;
    class DynamicObject;

    enum class EJsonErrorCode
    {
        TypeMismatch,
        OutOfRange,
        NonFiniteNumber,
        UnknownField,
        MissingField,
        InvalidEnum,
        InvalidBase64,
        AmbiguousVariant,
        UnsupportedMapKey,
        DuplicateItem,
        DepthExceeded,
        NotConstructible,
        UnsupportedType,
        UnknownType
    };

    struct FJsonError
    {
        EJsonErrorCode Code;
        std::string Path;
        std::string Message;
    };

    struct FJsonSerializeOptions
    {
        int MaxDepth = 64;
        bool bOmitEmptyOptional = true;
    };

    struct FJsonDeserializeOptions
    {
        int MaxDepth = 64;
        bool bAllowUnknownFields = false;
        bool bRequireNonOptionalFields = true;
    };

    /** 字段编解码只保存函数指针。Registry 透传到嵌套结构体、枚举与 Schema 查询。 */
    struct FJsonPropertyCodec
    {
        std::expected<FJsonValue, FJsonError> (*ToJson)(const void* Value, const TypeRegistry*,
                                                        const FJsonSerializeOptions&, std::string_view Path);
        std::expected<void, FJsonError> (*FromJson)(void* Value, const TypeRegistry*, const FJsonValue&,
                                                    const FJsonDeserializeOptions&, std::string_view Path);
        FJsonValue (*BuildSchema)(const TypeRegistry*, std::string_view Path);
        std::expected<FJsonValue, FJsonError> (*AnyToJson)(const std::any&, const TypeRegistry*,
                                                           const FJsonSerializeOptions&, std::string_view, int);
        std::expected<std::any, FJsonError> (*AnyFromJson)(const TypeRegistry*, const FJsonValue&,
                                                           const FJsonDeserializeOptions&, std::string_view, int);
        bool (*IsEmptyOptional)(const std::any&) = nullptr;
        bool bOptional = false;
    };

    template<class T>
    [[nodiscard]] std::expected<FJsonValue, FJsonError> ToJson(const T& Value, const FJsonSerializeOptions& Options = {},
                                                               std::string_view Path = {});
    template<class T>
    [[nodiscard]] std::expected<FJsonValue, FJsonError> ToJson(const TypeRegistry& Registry, const T& Value,
                                                               const FJsonSerializeOptions& Options = {},
                                                               std::string_view Path = {});

    template<class T>
    [[nodiscard]] std::expected<T, FJsonError> FromJson(const FJsonValue& Value, const FJsonDeserializeOptions& Options = {},
                                                        std::string_view Path = {});
    template<class T>
    [[nodiscard]] std::expected<T, FJsonError> FromJson(const TypeRegistry& Registry, const FJsonValue& Value,
                                                        const FJsonDeserializeOptions& Options = {},
                                                        std::string_view Path = {});

    template<class T>
    [[nodiscard]] std::expected<void, FJsonError> FromJsonInto(T& Target, const FJsonValue& Value,
                                                               const FJsonDeserializeOptions& Options = {},
                                                               std::string_view Path = {});
    template<class T>
    [[nodiscard]] std::expected<void, FJsonError> FromJsonInto(const TypeRegistry& Registry, T& Target,
                                                               const FJsonValue& Value,
                                                               const FJsonDeserializeOptions& Options = {},
                                                               std::string_view Path = {});

    template<class T>
    [[nodiscard]] std::expected<FJsonValue, FJsonError> BuildJsonSchema();
    template<class T>
    [[nodiscard]] std::expected<FJsonValue, FJsonError> BuildJsonSchema(const TypeRegistry& Registry);

    [[nodiscard]] std::expected<FJsonValue, FJsonError> ToJson(const TypeRegistry& Registry, const DynamicObject& Object,
                                                               const FJsonSerializeOptions& Options = {});
    [[nodiscard]] std::expected<DynamicObject, FJsonError> FromJson(const TypeRegistry& Registry, std::string_view TypeName,
                                                                    const FJsonValue& Value,
                                                                    const FJsonDeserializeOptions& Options = {});
    [[nodiscard]] std::expected<FJsonValue, FJsonError> BuildJsonSchema(const TypeRegistry& Registry, std::string_view TypeName);

    namespace Detail
    {
        inline FJsonError MakeJsonError(EJsonErrorCode Code, std::string_view Path, std::string Message)
        {
            return FJsonError{Code, std::string(Path), std::move(Message)};
        }

        inline std::string JsonPointer(std::string_view Base, std::string_view Token)
        {
            std::string Path;
            Path.reserve(Base.size() + Token.size() + 3);
            Path.append(Base);
            Path.push_back('/');
            for (char Character : Token)
            {
                if (Character == '~')
                    Path += "~0";
                else if (Character == '/')
                    Path += "~1";
                else
                    Path.push_back(Character);
            }
            return Path;
        }

        inline std::string JsonPointerIndex(std::string_view Base, std::size_t Index)
        {
            return JsonPointer(Base, std::to_string(Index));
        }

        inline std::string SchemaRef(std::string_view Name)
        {
            return "#/$defs" + JsonPointer("", Name);
        }

        template<class T>
        struct TIsOptional : std::false_type {};
        template<class T>
        struct TIsOptional<std::optional<T>> : std::true_type {};

        template<class T>
        struct TIsVariant : std::false_type {};
        template<class... T>
        struct TIsVariant<std::variant<T...>> : std::true_type {};

        template<class T>
        struct TIsVector : std::false_type {};
        template<class T, class Alloc>
        struct TIsVector<std::vector<T, Alloc>> : std::true_type {};

        template<class T>
        struct TIsDeque : std::false_type {};
        template<class T, class Alloc>
        struct TIsDeque<std::deque<T, Alloc>> : std::true_type {};

        template<class T>
        struct TIsList : std::false_type {};
        template<class T, class Alloc>
        struct TIsList<std::list<T, Alloc>> : std::true_type {};

        template<class T>
        struct TIsArray : std::false_type {};
        template<class T, std::size_t N>
        struct TIsArray<std::array<T, N>> : std::true_type {};

        template<class T>
        struct TIsSet : std::false_type {};
        template<class T, class... Rest>
        struct TIsSet<std::set<T, Rest...>> : std::true_type {};
        template<class T, class... Rest>
        struct TIsSet<std::unordered_set<T, Rest...>> : std::true_type {};

        template<class T>
        struct TIsMap : std::false_type {};
        template<class Key, class Value, class... Rest>
        struct TIsMap<std::map<Key, Value, Rest...>> : std::true_type {};
        template<class Key, class Value, class... Rest>
        struct TIsMap<std::unordered_map<Key, Value, Rest...>> : std::true_type {};

        template<class T>
        struct TIsByteVector : std::false_type {};
        template<class Alloc>
        struct TIsByteVector<std::vector<std::byte, Alloc>> : std::true_type {};

        template<class T>
        struct TIsBoolVector : std::false_type {};
        template<class Alloc>
        struct TIsBoolVector<std::vector<bool, Alloc>> : std::true_type {};

        template<class T>
        inline constexpr bool IsByteString = std::is_same_v<T, FByteBuffer> || TIsByteVector<T>::value;

        template<class T>
        inline constexpr bool IsSequence = (TIsVector<T>::value || TIsDeque<T>::value || TIsList<T>::value) && !IsByteString<T>;

        template<class T>
        inline constexpr bool IsJsonBuiltin =
            TIsOptional<T>::value || TIsVariant<T>::value || IsByteString<T> || IsSequence<T> || TIsArray<T>::value ||
            TIsSet<T>::value || TIsMap<T>::value || std::is_same_v<T, bool> || std::is_integral_v<T> ||
            std::is_same_v<T, float> || std::is_same_v<T, double> || std::is_same_v<T, std::string> ||
            std::is_same_v<T, std::monostate>;

        inline constexpr int JsonNull = 1 << 0;
        inline constexpr int JsonBoolean = 1 << 1;
        inline constexpr int JsonNumber = 1 << 2;
        inline constexpr int JsonString = 1 << 3;
        inline constexpr int JsonArray = 1 << 4;
        inline constexpr int JsonObject = 1 << 5;

        template<class T>
        constexpr int JsonCategoryMask();

        template<class... Ts>
        constexpr int VariantCategoryMask()
        {
            return (JsonCategoryMask<Ts>() | ...);
        }

        template<class T>
        constexpr int JsonCategoryMask()
        {
            using Clean = std::remove_cvref_t<T>;
            if constexpr (TIsOptional<Clean>::value)
                return JsonCategoryMask<typename Clean::value_type>() | JsonNull;
            else if constexpr (TIsVariant<Clean>::value)
                return []<class... Ts>(std::variant<Ts...>*) { return VariantCategoryMask<Ts...>(); }(
                    static_cast<Clean*>(nullptr));
            else if constexpr (std::is_same_v<Clean, std::monostate>)
                return JsonNull;
            else if constexpr (std::is_same_v<Clean, bool>)
                return JsonBoolean;
            else if constexpr (std::is_integral_v<Clean> ||
                               (std::is_floating_point_v<Clean> && !std::is_same_v<Clean, long double>))
                return JsonNumber;
            else if constexpr (std::is_same_v<Clean, std::string> || std::is_enum_v<Clean> || IsByteString<Clean>)
                return JsonString;
            else if constexpr (IsSequence<Clean> || TIsArray<Clean>::value || TIsSet<Clean>::value)
                return JsonArray;
            else if constexpr (std::is_pointer_v<Clean>)
                return 0;
            else
                return JsonObject;
        }

        inline int JsonCategoryBit(const FJsonValue& Value)
        {
            switch (Value.Type())
            {
            case FJsonValue::EType::Null: return JsonNull;
            case FJsonValue::EType::Boolean: return JsonBoolean;
            case FJsonValue::EType::Integer:
            case FJsonValue::EType::Number: return JsonNumber;
            case FJsonValue::EType::String: return JsonString;
            case FJsonValue::EType::Array: return JsonArray;
            case FJsonValue::EType::Object: return JsonObject;
            }
            return 0;
        }

        inline bool IntegerFitsDouble(std::int64_t Value)
        {
            const double AsDouble = static_cast<double>(Value);
            constexpr double Limit = 9223372036854775808.0;
            if (!(AsDouble >= -Limit && AsDouble < Limit))
                return false;
            return static_cast<std::int64_t>(AsDouble) == Value;
        }

        inline bool IntegerFitsDouble(std::uint64_t Value)
        {
            const double AsDouble = static_cast<double>(Value);
            constexpr double Limit = 18446744073709551616.0;
            if (!(AsDouble >= 0.0 && AsDouble < Limit))
                return false;
            return static_cast<std::uint64_t>(AsDouble) == Value;
        }

        struct FSchemaState
        {
            std::vector<std::type_index> Stack;
            std::map<std::string, FJsonValue, std::less<>> Defs;
            std::optional<FJsonError> Error;
        };

        inline FSchemaState*& SchemaState()
        {
            static thread_local FSchemaState* State = nullptr;
            return State;
        }

        struct FSchemaGuard
        {
            FSchemaState Local;
            bool bOwner = false;

            FSchemaGuard()
            {
                if (SchemaState() == nullptr)
                {
                    bOwner = true;
                    SchemaState() = &Local;
                }
            }

            FSchemaGuard(const FSchemaGuard&) = delete;
            FSchemaGuard& operator=(const FSchemaGuard&) = delete;

            ~FSchemaGuard()
            {
                if (bOwner && SchemaState() == &Local)
                    SchemaState() = nullptr;
            }

            [[nodiscard]] std::optional<FJsonError> Error() const
            {
                if (!bOwner || !Local.Error)
                    return std::nullopt;
                return Local.Error;
            }

            void Finish(FJsonValue& Schema) const
            {
                if (!bOwner || Local.Error || Local.Defs.empty() || !Schema.IsObject())
                    return;
                FJsonValue::Object Defs;
                for (const auto& [Name, Value] : Local.Defs)
                    Defs.emplace(Name, Value);
                Schema.AsObject().insert_or_assign("$defs", FJsonValue(std::move(Defs)));
            }
        };

        [[nodiscard]] std::expected<FJsonValue, FJsonError> WriteJsonEnum(const TypeRegistry* Registry,
                                                                          const std::any& Value, std::string_view Path);
        [[nodiscard]] std::expected<std::any, FJsonError> ReadJsonEnum(const TypeRegistry* Registry, std::type_index Type,
                                                                       const FJsonValue& Value, std::string_view Path);
        [[nodiscard]] std::expected<FJsonValue, FJsonError> WriteJsonClass(const TypeRegistry* Registry,
                                                                           std::type_index Type, const void* Object,
                                                                           const FJsonSerializeOptions& Options,
                                                                           std::string_view Path, int Depth);
        [[nodiscard]] std::expected<void, FJsonError> ReadJsonClass(const TypeRegistry* Registry, std::type_index Type,
                                                                    void* Object, const FJsonValue& Value,
                                                                    const FJsonDeserializeOptions& Options,
                                                                    std::string_view Path, int Depth);
        [[nodiscard]] std::expected<FJsonValue, FJsonError> SchemaJsonClass(const TypeRegistry* Registry,
                                                                            std::type_index Type);
        [[nodiscard]] std::expected<FJsonValue, FJsonError> SchemaJsonEnum(const TypeRegistry* Registry,
                                                                           std::type_index Type);

        template<class T>
        std::expected<FJsonValue, FJsonError> WriteJson(const TypeRegistry* Registry, const T& Value,
                                                        const FJsonSerializeOptions& Options, std::string_view Path,
                                                        int Depth);
        template<class T>
        std::expected<T, FJsonError> ReadJson(const TypeRegistry* Registry, const FJsonValue& Value,
                                              const FJsonDeserializeOptions& Options, std::string_view Path, int Depth);
        template<class T>
        std::expected<FJsonValue, FJsonError> SchemaFor(const TypeRegistry* Registry);

        inline std::expected<FJsonValue, FJsonError> DepthError(std::string_view Path)
        {
            return std::unexpected(MakeJsonError(EJsonErrorCode::DepthExceeded, Path, "JSON nesting exceeds MaxDepth"));
        }

        template<class T>
        std::expected<FJsonValue, FJsonError> WriteScalar(const T& Value, std::string_view Path)
        {
            if constexpr (std::is_same_v<T, std::monostate>)
                return FJsonValue(nullptr);
            else if constexpr (std::is_same_v<T, bool>)
                return FJsonValue(Value);
            else if constexpr (std::is_integral_v<T>)
            {
                if constexpr (std::is_signed_v<T>)
                    return FJsonValue(static_cast<std::int64_t>(Value));
                else
                {
                    const auto Number = static_cast<std::uint64_t>(Value);
                    return FJsonValue::FromUnsignedInteger(Number);
                }
            }
            else if constexpr (std::is_same_v<T, float> || std::is_same_v<T, double>)
            {
                const double Number = static_cast<double>(Value);
                if (!std::isfinite(Number))
                    return std::unexpected(MakeJsonError(EJsonErrorCode::NonFiniteNumber, Path, "non-finite number"));
                return FJsonValue(Number);
            }
            else if constexpr (std::is_same_v<T, std::string>)
                return FJsonValue(Value);
            else if constexpr (std::is_same_v<T, FByteBuffer>)
                return FJsonValue(EncodeBase64(Value.Span()));
            else if constexpr (TIsByteVector<T>::value)
                return FJsonValue(EncodeBase64(FByteSpan(Value.data(), Value.size())));
            else
                return std::unexpected(MakeJsonError(EJsonErrorCode::UnsupportedType, Path, "type has no JSON conversion"));
        }

        template<class T>
        std::expected<T, FJsonError> ReadScalar(const FJsonValue& Value, std::string_view Path)
        {
            if constexpr (std::is_same_v<T, std::monostate>)
            {
                if (!Value.IsNull())
                    return std::unexpected(MakeJsonError(EJsonErrorCode::TypeMismatch, Path, "JSON type does not match the target"));
                return std::monostate{};
            }
            else if constexpr (std::is_same_v<T, bool>)
            {
                if (!Value.IsBoolean())
                    return std::unexpected(MakeJsonError(EJsonErrorCode::TypeMismatch, Path, "JSON type does not match the target"));
                return Value.AsBoolean();
            }
            else if constexpr (std::is_integral_v<T>)
            {
                if (!Value.IsInteger())
                    return std::unexpected(MakeJsonError(EJsonErrorCode::TypeMismatch, Path, "JSON type does not match the target"));
                if constexpr (std::is_unsigned_v<T>)
                {
                    std::uint64_t Number = 0;
                    if (Value.IsUnsignedInteger())
                        Number = Value.AsUnsignedInteger();
                    else
                    {
                        const std::int64_t Signed = Value.AsInteger();
                        if (Signed < 0)
                            return std::unexpected(MakeJsonError(EJsonErrorCode::OutOfRange, Path,
                                                                 "value is outside the representable range"));
                        Number = static_cast<std::uint64_t>(Signed);
                    }
                    if (Number > static_cast<std::uint64_t>(std::numeric_limits<T>::max()))
                        return std::unexpected(MakeJsonError(EJsonErrorCode::OutOfRange, Path, "value is outside the representable range"));
                    return static_cast<T>(Number);
                }
                else
                {
                    if (Value.IsUnsignedInteger())
                        return std::unexpected(MakeJsonError(EJsonErrorCode::OutOfRange, Path,
                                                             "value is outside the representable range"));
                    const std::int64_t Number = Value.AsInteger();
                    const auto Minimum = static_cast<std::int64_t>(std::numeric_limits<T>::min());
                    const auto Maximum = static_cast<std::int64_t>(std::numeric_limits<T>::max());
                    if (Number < Minimum || Number > Maximum)
                        return std::unexpected(MakeJsonError(EJsonErrorCode::OutOfRange, Path, "value is outside the representable range"));
                    return static_cast<T>(Number);
                }
            }
            else if constexpr (std::is_same_v<T, float> || std::is_same_v<T, double>)
            {
                if (Value.IsInteger())
                {
                    double AsDouble = 0.0;
                    if (Value.IsUnsignedInteger())
                    {
                        const std::uint64_t Number = Value.AsUnsignedInteger();
                        if (!IntegerFitsDouble(Number))
                            return std::unexpected(MakeJsonError(EJsonErrorCode::OutOfRange, Path,
                                                                 "integer is not exactly representable"));
                        AsDouble = static_cast<double>(Number);
                    }
                    else
                    {
                        const std::int64_t Number = Value.AsInteger();
                        if (!IntegerFitsDouble(Number))
                            return std::unexpected(MakeJsonError(EJsonErrorCode::OutOfRange, Path,
                                                                 "integer is not exactly representable"));
                        AsDouble = static_cast<double>(Number);
                    }
                    if constexpr (std::is_same_v<T, float>)
                    {
                        const float AsFloat = static_cast<float>(AsDouble);
                        if (!std::isfinite(AsFloat) || static_cast<double>(AsFloat) != AsDouble)
                            return std::unexpected(MakeJsonError(EJsonErrorCode::OutOfRange, Path,
                                                                 "integer is not exactly representable"));
                        return AsFloat;
                    }
                    else
                        return static_cast<T>(AsDouble);
                }
                if (Value.Type() != FJsonValue::EType::Number)
                    return std::unexpected(MakeJsonError(EJsonErrorCode::TypeMismatch, Path, "JSON type does not match the target"));
                const double Number = Value.AsNumber();
                if (!std::isfinite(Number))
                    return std::unexpected(MakeJsonError(EJsonErrorCode::NonFiniteNumber, Path, "non-finite number"));
                if constexpr (std::is_same_v<T, float>)
                {
                    if (std::fabs(Number) > static_cast<double>(std::numeric_limits<float>::max()))
                        return std::unexpected(MakeJsonError(EJsonErrorCode::OutOfRange, Path, "value is outside the representable range"));
                    const float AsFloat = static_cast<float>(Number);
                    if (!std::isfinite(AsFloat))
                        return std::unexpected(MakeJsonError(EJsonErrorCode::OutOfRange, Path, "value is outside the representable range"));
                    return AsFloat;
                }
                else
                    return static_cast<T>(Number);
            }
            else if constexpr (std::is_same_v<T, std::string>)
            {
                if (!Value.IsString())
                    return std::unexpected(MakeJsonError(EJsonErrorCode::TypeMismatch, Path, "JSON type does not match the target"));
                return Value.AsString();
            }
            else if constexpr (IsByteString<T>)
            {
                if (!Value.IsString())
                    return std::unexpected(MakeJsonError(EJsonErrorCode::TypeMismatch, Path, "JSON type does not match the target"));
                auto Decoded = DecodeBase64(Value.AsString());
                if (!Decoded)
                    return std::unexpected(MakeJsonError(EJsonErrorCode::InvalidBase64, Path, "invalid base64: " + Decoded.error()));
                if constexpr (std::is_same_v<T, FByteBuffer>)
                    return std::move(*Decoded);
                else
                    return T(Decoded->begin(), Decoded->end());
            }
            else
                return std::unexpected(MakeJsonError(EJsonErrorCode::UnsupportedType, Path, "type has no JSON conversion"));
        }

        template<class T>
        FJsonValue ScalarSchema()
        {
            FJsonValue::Object Schema;
            if constexpr (std::is_same_v<T, bool>)
                Schema.emplace("type", FJsonValue("boolean"));
            else if constexpr (std::is_integral_v<T>)
            {
                Schema.emplace("type", FJsonValue("integer"));
                if constexpr (std::is_signed_v<T>)
                {
                    Schema.emplace("minimum", FJsonValue(static_cast<std::int64_t>(std::numeric_limits<T>::min())));
                    Schema.emplace("maximum", FJsonValue(static_cast<std::int64_t>(std::numeric_limits<T>::max())));
                }
                else
                {
                    Schema.emplace("minimum", FJsonValue(std::int64_t{0}));
                    Schema.emplace("maximum", FJsonValue::FromUnsignedInteger(
                        static_cast<std::uint64_t>(std::numeric_limits<T>::max())));
                }
            }
            else if constexpr (std::is_same_v<T, float> || std::is_same_v<T, double>)
                Schema.emplace("type", FJsonValue("number"));
            else if constexpr (IsByteString<T>)
            {
                Schema.emplace("type", FJsonValue("string"));
                Schema.emplace("contentEncoding", FJsonValue("base64"));
            }
            else
                Schema.emplace("type", FJsonValue("string"));
            return FJsonValue(std::move(Schema));
        }

        template<class Container>
        std::expected<FJsonValue, FJsonError> WriteSequence(const TypeRegistry* Registry, const Container& Values,
                                                            const FJsonSerializeOptions& Options, std::string_view Path,
                                                            int Depth)
        {
            if constexpr (TIsByteVector<Container>::value)
                return WriteScalar<Container>(Values, Path);
            FJsonValue::Array Items;
            Items.reserve(Values.size());
            if constexpr (TIsBoolVector<Container>::value)
            {
                for (std::size_t Index = 0; Index < Values.size(); ++Index)
                {
                    const bool Item = Values[Index];
                    auto Encoded = WriteJson(Registry, Item, Options, JsonPointerIndex(Path, Index), Depth + 1);
                    if (!Encoded)
                        return std::unexpected(Encoded.error());
                    Items.push_back(std::move(*Encoded));
                }
            }
            else
            {
                std::size_t Index = 0;
                for (const auto& Item : Values)
                {
                    auto Encoded = WriteJson(Registry, Item, Options, JsonPointerIndex(Path, Index), Depth + 1);
                    if (!Encoded)
                        return std::unexpected(Encoded.error());
                    Items.push_back(std::move(*Encoded));
                    ++Index;
                }
            }
            return FJsonValue(std::move(Items));
        }

        template<class Container>
        std::expected<Container, FJsonError> ReadSequence(const TypeRegistry* Registry, const FJsonValue& Value,
                                                          const FJsonDeserializeOptions& Options, std::string_view Path,
                                                          int Depth)
        {
            using Element = typename Container::value_type;
            if (!Value.IsArray())
                return std::unexpected(MakeJsonError(EJsonErrorCode::TypeMismatch, Path, "JSON type does not match the target"));
            Container Result;
            const auto& Items = Value.AsArray();
            if constexpr (requires(Container& Out, std::size_t Count) { Out.reserve(Count); })
                Result.reserve(Items.size());
            for (std::size_t Index = 0; Index < Items.size(); ++Index)
            {
                auto Item = ReadJson<Element>(Registry, Items[Index], Options, JsonPointerIndex(Path, Index), Depth + 1);
                if (!Item)
                    return std::unexpected(Item.error());
                Result.push_back(std::move(*Item));
            }
            return Result;
        }

        template<class Element, std::size_t Count>
        std::expected<FJsonValue, FJsonError> WriteArray(const TypeRegistry* Registry,
                                                         const std::array<Element, Count>& Values,
                                                         const FJsonSerializeOptions& Options, std::string_view Path, int Depth)
        {
            FJsonValue::Array Items;
            Items.reserve(Count);
            for (std::size_t Index = 0; Index < Count; ++Index)
            {
                auto Encoded = WriteJson(Registry, Values[Index], Options, JsonPointerIndex(Path, Index), Depth + 1);
                if (!Encoded)
                    return std::unexpected(Encoded.error());
                Items.push_back(std::move(*Encoded));
            }
            return FJsonValue(std::move(Items));
        }

        template<class Element, std::size_t Count>
        std::expected<std::array<Element, Count>, FJsonError> ReadArray(const TypeRegistry* Registry,
                                                                        const FJsonValue& Value,
                                                                        const FJsonDeserializeOptions& Options,
                                                                        std::string_view Path, int Depth)
        {
            if (!Value.IsArray())
                return std::unexpected(MakeJsonError(EJsonErrorCode::TypeMismatch, Path, "JSON type does not match the target"));
            const auto& Items = Value.AsArray();
            if (Items.size() != Count)
                return std::unexpected(MakeJsonError(EJsonErrorCode::OutOfRange, Path, "array length does not match std::array"));
            if constexpr (!std::is_default_constructible_v<std::array<Element, Count>> ||
                          !std::is_move_assignable_v<std::array<Element, Count>>)
                return std::unexpected(MakeJsonError(EJsonErrorCode::NotConstructible, Path, "type cannot be default constructed"));
            else
            {
                std::array<Element, Count> Result{};
                for (std::size_t Index = 0; Index < Count; ++Index)
                {
                    auto Item = ReadJson<Element>(Registry, Items[Index], Options, JsonPointerIndex(Path, Index), Depth + 1);
                    if (!Item)
                        return std::unexpected(Item.error());
                    Result[Index] = std::move(*Item);
                }
                return Result;
            }
        }

        template<class Container>
        std::expected<FJsonValue, FJsonError> WriteSet(const TypeRegistry* Registry, const Container& Values,
                                                       const FJsonSerializeOptions& Options, std::string_view Path, int Depth)
        {
            FJsonValue::Array Items;
            Items.reserve(Values.size());
            std::size_t Index = 0;
            for (const auto& Item : Values)
            {
                auto Encoded = WriteJson(Registry, Item, Options, JsonPointerIndex(Path, Index), Depth + 1);
                if (!Encoded)
                    return std::unexpected(Encoded.error());
                Items.push_back(std::move(*Encoded));
                ++Index;
            }
            return FJsonValue(std::move(Items));
        }

        template<class Container>
        std::expected<Container, FJsonError> ReadSet(const TypeRegistry* Registry, const FJsonValue& Value,
                                                     const FJsonDeserializeOptions& Options, std::string_view Path,
                                                     int Depth)
        {
            using Element = typename Container::value_type;
            if (!Value.IsArray())
                return std::unexpected(MakeJsonError(EJsonErrorCode::TypeMismatch, Path, "JSON type does not match the target"));
            if constexpr (!requires(Container& Out, const Element& Item) { Out.contains(Item); Out.insert(Item); })
                return std::unexpected(MakeJsonError(EJsonErrorCode::UnsupportedType, Path, "type has no JSON conversion"));
            else
            {
                Container Result;
                const auto& Items = Value.AsArray();
                for (std::size_t Index = 0; Index < Items.size(); ++Index)
                {
                    auto Item = ReadJson<Element>(Registry, Items[Index], Options, JsonPointerIndex(Path, Index), Depth + 1);
                    if (!Item)
                        return std::unexpected(Item.error());
                    if (Result.contains(*Item))
                        return std::unexpected(MakeJsonError(EJsonErrorCode::DuplicateItem, JsonPointerIndex(Path, Index),
                                                             "duplicate set item"));
                    Result.insert(std::move(*Item));
                }
                return Result;
            }
        }

        template<class Container>
        std::expected<FJsonValue, FJsonError> WriteMap(const TypeRegistry* Registry, const Container& Values,
                                                       const FJsonSerializeOptions& Options, std::string_view Path, int Depth)
        {
            using Key = typename Container::key_type;
            if constexpr (!std::is_same_v<Key, std::string> && !std::is_enum_v<Key>)
                return std::unexpected(MakeJsonError(EJsonErrorCode::UnsupportedMapKey, Path,
                                                     "map key type cannot be represented as a JSON object key"));
            else
            {
                FJsonValue::Object Object;
                for (const auto& [KeyValue, Mapped] : Values)
                {
                    std::string Name;
                    if constexpr (std::is_same_v<Key, std::string>)
                        Name = KeyValue;
                    else
                    {
                        auto Encoded = WriteJsonEnum(Registry, std::any(KeyValue), Path);
                        if (!Encoded)
                            return std::unexpected(Encoded.error());
                        Name = Encoded->AsString();
                    }
                    const std::string Child = JsonPointer(Path, Name);
                    auto Encoded = WriteJson(Registry, Mapped, Options, Child, Depth + 1);
                    if (!Encoded)
                        return std::unexpected(Encoded.error());
                    Object.emplace(std::move(Name), std::move(*Encoded));
                }
                return FJsonValue(std::move(Object));
            }
        }

        template<class Container>
        std::expected<Container, FJsonError> ReadMap(const TypeRegistry* Registry, const FJsonValue& Value,
                                                     const FJsonDeserializeOptions& Options, std::string_view Path,
                                                     int Depth)
        {
            using Key = typename Container::key_type;
            using Mapped = typename Container::mapped_type;
            if constexpr (!std::is_same_v<Key, std::string> && !std::is_enum_v<Key>)
                return std::unexpected(MakeJsonError(EJsonErrorCode::UnsupportedMapKey, Path,
                                                     "map key type cannot be represented as a JSON object key"));
            else if (!Value.IsObject())
                return std::unexpected(MakeJsonError(EJsonErrorCode::TypeMismatch, Path, "JSON type does not match the target"));
            else
            {
                Container Result;
                for (const auto& [Name, Child] : Value.AsObject())
                {
                    const std::string ChildPath = JsonPointer(Path, Name);
                    Key KeyValue{};
                    if constexpr (std::is_same_v<Key, std::string>)
                        KeyValue = Name;
                    else
                    {
                        auto Decoded = ReadJsonEnum(Registry, typeid(Key), FJsonValue(Name), ChildPath);
                        if (!Decoded)
                            return std::unexpected(Decoded.error());
                        auto* Typed = std::any_cast<Key>(&*Decoded);
                        if (!Typed)
                            return std::unexpected(MakeJsonError(EJsonErrorCode::TypeMismatch, ChildPath,
                                                                 "JSON type does not match the target"));
                        KeyValue = *Typed;
                    }
                    auto MappedValue = ReadJson<Mapped>(Registry, Child, Options, ChildPath, Depth + 1);
                    if (!MappedValue)
                        return std::unexpected(MappedValue.error());
                    if constexpr (requires { Result.contains(KeyValue); })
                    {
                        if (Result.contains(KeyValue))
                            return std::unexpected(MakeJsonError(EJsonErrorCode::DuplicateItem, ChildPath,
                                                                 "duplicate map key"));
                    }
                    Result.insert_or_assign(std::move(KeyValue), std::move(*MappedValue));
                }
                return Result;
            }
        }

        template<class... Ts>
        std::expected<FJsonValue, FJsonError> WriteVariant(const TypeRegistry* Registry, const std::variant<Ts...>& Value,
                                                           const FJsonSerializeOptions& Options, std::string_view Path, int Depth)
        {
            if (Value.valueless_by_exception())
                return std::unexpected(MakeJsonError(EJsonErrorCode::UnsupportedType, Path, "type has no JSON conversion"));
            return std::visit([&](const auto& Item) { return WriteJson(Registry, Item, Options, Path, Depth); }, Value);
        }

        template<class... Ts>
        std::expected<std::variant<Ts...>, FJsonError> ReadVariant(const TypeRegistry* Registry, const FJsonValue& Value,
                                                                   const FJsonDeserializeOptions& Options,
                                                                   std::string_view Path, int Depth)
        {
            const int Bit = JsonCategoryBit(Value);
            int Count = 0;
            int Found = -1;
            int Index = 0;
            auto Consider = [&]<class T>()
            {
                if ((JsonCategoryMask<T>() & Bit) != 0)
                {
                    ++Count;
                    Found = Index;
                }
                ++Index;
            };
            (Consider.template operator()<Ts>(), ...);
            if (Count == 0)
                return std::unexpected(MakeJsonError(EJsonErrorCode::TypeMismatch, Path, "JSON type does not match the target"));
            if (Count > 1)
                return std::unexpected(MakeJsonError(EJsonErrorCode::AmbiguousVariant, Path,
                                                     "variant alternatives share a JSON category"));

            std::expected<std::variant<Ts...>, FJsonError> Result = std::unexpected(
                MakeJsonError(EJsonErrorCode::TypeMismatch, Path, "JSON type does not match the target"));
            auto ParseAt = [&]<std::size_t I>()
            {
                using T = std::variant_alternative_t<I, std::variant<Ts...>>;
                auto Parsed = ReadJson<T>(Registry, Value, Options, Path, Depth);
                if (!Parsed)
                    Result = std::unexpected(Parsed.error());
                else
                    Result = std::variant<Ts...>(std::in_place_index<I>, std::move(*Parsed));
            };
            [&]<std::size_t... Is>(std::index_sequence<Is...>)
            {
                ((static_cast<std::size_t>(Found) == Is ? (ParseAt.template operator()<Is>(), 0) : 0), ...);
            }(std::index_sequence_for<Ts...>{});
            return Result;
        }

        template<class T>
        std::expected<FJsonValue, FJsonError> WriteOptional(const TypeRegistry* Registry, const std::optional<T>& Value,
                                                            const FJsonSerializeOptions& Options, std::string_view Path, int Depth)
        {
            if (!Value)
                return FJsonValue(nullptr);
            return WriteJson(Registry, *Value, Options, Path, Depth);
        }

        template<class T>
        std::expected<std::optional<T>, FJsonError> ReadOptional(const TypeRegistry* Registry, const FJsonValue& Value,
                                                                 const FJsonDeserializeOptions& Options,
                                                                 std::string_view Path, int Depth)
        {
            if (Value.IsNull())
                return std::optional<T>{};
            auto Parsed = ReadJson<T>(Registry, Value, Options, Path, Depth);
            if (!Parsed)
                return std::unexpected(Parsed.error());
            return std::optional<T>(std::move(*Parsed));
        }

        template<class T>
        std::expected<FJsonValue, FJsonError> SchemaItems(const TypeRegistry* Registry)
        {
            auto Item = SchemaFor<T>(Registry);
            if (!Item)
                return std::unexpected(Item.error());
            FJsonValue::Object Schema;
            Schema.emplace("items", std::move(*Item));
            Schema.emplace("type", FJsonValue("array"));
            return FJsonValue(std::move(Schema));
        }

        template<class T>
        std::expected<FJsonValue, FJsonError> WriteJson(const TypeRegistry* Registry, const T& Value,
                                                        const FJsonSerializeOptions& Options, std::string_view Path, int Depth)
        {
            if (Depth > Options.MaxDepth)
                return DepthError(Path);
            if constexpr (TIsOptional<T>::value)
                return WriteOptional(Registry, Value, Options, Path, Depth);
            else if constexpr (TIsVariant<T>::value)
                return WriteVariant(Registry, Value, Options, Path, Depth);
            else if constexpr (TIsMap<T>::value)
                return WriteMap(Registry, Value, Options, Path, Depth);
            else if constexpr (TIsSet<T>::value)
                return WriteSet(Registry, Value, Options, Path, Depth);
            else if constexpr (TIsArray<T>::value)
                return WriteArray(Registry, Value, Options, Path, Depth);
            else if constexpr (IsSequence<T> || TIsByteVector<T>::value)
                return WriteSequence(Registry, Value, Options, Path, Depth);
            else if constexpr (std::is_same_v<T, bool> || std::is_integral_v<T> || std::is_same_v<T, float> ||
                               std::is_same_v<T, double> || std::is_same_v<T, std::string> || IsByteString<T> ||
                               std::is_same_v<T, std::monostate>)
                return WriteScalar<T>(Value, Path);
            else if constexpr (std::is_enum_v<T>)
                return WriteJsonEnum(Registry, std::any(Value), Path);
            else if constexpr (std::is_class_v<T>)
                return WriteJsonClass(Registry, typeid(T), std::addressof(Value), Options, Path, Depth);
            else
                return std::unexpected(MakeJsonError(EJsonErrorCode::UnsupportedType, Path, "type has no JSON conversion"));
        }

        template<class T>
        std::expected<T, FJsonError> ReadJson(const TypeRegistry* Registry, const FJsonValue& Value,
                                              const FJsonDeserializeOptions& Options, std::string_view Path, int Depth)
        {
            if (Depth > Options.MaxDepth)
                return std::unexpected(DepthError(Path).error());
            if constexpr (TIsOptional<T>::value)
                return ReadOptional<typename T::value_type>(Registry, Value, Options, Path, Depth);
            else if constexpr (TIsVariant<T>::value)
                return [&]<class... Ts>(std::variant<Ts...>*) {
                    return ReadVariant<Ts...>(Registry, Value, Options, Path, Depth);
                }(static_cast<T*>(nullptr));
            else if constexpr (TIsMap<T>::value)
                return ReadMap<T>(Registry, Value, Options, Path, Depth);
            else if constexpr (TIsSet<T>::value)
                return ReadSet<T>(Registry, Value, Options, Path, Depth);
            else if constexpr (TIsArray<T>::value)
                return ReadArray<typename T::value_type, std::tuple_size_v<T>>(Registry, Value, Options, Path, Depth);
            else if constexpr (IsSequence<T>)
                return ReadSequence<T>(Registry, Value, Options, Path, Depth);
            else if constexpr (std::is_same_v<T, bool> || std::is_integral_v<T> || std::is_same_v<T, float> ||
                               std::is_same_v<T, double> || std::is_same_v<T, std::string> || IsByteString<T> ||
                               std::is_same_v<T, std::monostate>)
                return ReadScalar<T>(Value, Path);
            else if constexpr (std::is_enum_v<T>)
            {
                auto Decoded = ReadJsonEnum(Registry, typeid(T), Value, Path);
                if (!Decoded)
                    return std::unexpected(Decoded.error());
                if (auto* Typed = std::any_cast<T>(&*Decoded))
                    return *Typed;
                return std::unexpected(MakeJsonError(EJsonErrorCode::TypeMismatch, Path, "JSON type does not match the target"));
            }
            else if constexpr (std::is_class_v<T>)
            {
                if constexpr (!std::is_default_constructible_v<T> || !std::is_move_constructible_v<T>)
                    return std::unexpected(MakeJsonError(EJsonErrorCode::NotConstructible, Path, "type cannot be default constructed"));
                else
                {
                    T Object{};
                    auto Status = ReadJsonClass(Registry, typeid(T), &Object, Value, Options, Path, Depth);
                    if (!Status)
                        return std::unexpected(Status.error());
                    return Object;
                }
            }
            else
                return std::unexpected(MakeJsonError(EJsonErrorCode::UnsupportedType, Path, "type has no JSON conversion"));
        }

        template<class Key, class Mapped>
        std::expected<FJsonValue, FJsonError> SchemaMap(const TypeRegistry* Registry)
        {
            if constexpr (!std::is_same_v<Key, std::string> && !std::is_enum_v<Key>)
                return std::unexpected(MakeJsonError(EJsonErrorCode::UnsupportedMapKey, "",
                                                     "map key type cannot be represented as a JSON object key"));
            else
            {
                auto Items = SchemaFor<Mapped>(Registry);
                if (!Items)
                    return std::unexpected(Items.error());
                FJsonValue::Object Schema;
                Schema.emplace("additionalProperties", std::move(*Items));
                if constexpr (std::is_enum_v<Key>)
                {
                    auto Names = SchemaJsonEnum(Registry, typeid(Key));
                    if (!Names)
                        return std::unexpected(Names.error());
                    Schema.emplace("propertyNames", std::move(*Names));
                }
                Schema.emplace("type", FJsonValue("object"));
                return FJsonValue(std::move(Schema));
            }
        }

        template<class T>
        std::expected<FJsonValue, FJsonError> SchemaFor(const TypeRegistry* Registry)
        {
            if constexpr (TIsOptional<T>::value)
            {
                auto Inner = SchemaFor<typename T::value_type>(Registry);
                if (!Inner)
                    return std::unexpected(Inner.error());
                FJsonValue::Object NullSchema;
                NullSchema.emplace("type", FJsonValue("null"));
                FJsonValue::Array AnyOf;
                AnyOf.push_back(std::move(*Inner));
                AnyOf.push_back(FJsonValue(std::move(NullSchema)));
                FJsonValue::Object Schema;
                Schema.emplace("anyOf", FJsonValue(std::move(AnyOf)));
                return FJsonValue(std::move(Schema));
            }
            else if constexpr (TIsVariant<T>::value)
            {
                FJsonValue::Array AnyOf;
                std::optional<FJsonError> Failed;
                int Seen = 0;
                bool bAmbiguous = false;
                auto Add = [&]<class Alternative>()
                {
                    const int Mask = JsonCategoryMask<Alternative>();
                    if ((Seen & Mask) != 0)
                        bAmbiguous = true;
                    Seen |= Mask;
                    if (Failed)
                        return;
                    auto Item = SchemaFor<Alternative>(Registry);
                    if (!Item)
                        Failed = Item.error();
                    else
                        AnyOf.push_back(std::move(*Item));
                };
                [&]<class... Ts>(std::variant<Ts...>*) { (Add.template operator()<Ts>(), ...); }(static_cast<T*>(nullptr));
                if (bAmbiguous)
                    return std::unexpected(MakeJsonError(EJsonErrorCode::AmbiguousVariant, "",
                                                         "variant alternatives share a JSON category"));
                if (Failed)
                    return std::unexpected(*Failed);
                FJsonValue::Object Schema;
                Schema.emplace("anyOf", FJsonValue(std::move(AnyOf)));
                return FJsonValue(std::move(Schema));
            }
            else if constexpr (TIsMap<T>::value)
                return SchemaMap<typename T::key_type, typename T::mapped_type>(Registry);
            else if constexpr (TIsSet<T>::value)
            {
                auto Items = SchemaItems<typename T::value_type>(Registry);
                if (!Items)
                    return std::unexpected(Items.error());
                Items->AsObject().emplace("uniqueItems", FJsonValue(true));
                return std::move(*Items);
            }
            else if constexpr (TIsArray<T>::value)
            {
                auto Items = SchemaItems<typename T::value_type>(Registry);
                if (!Items)
                    return std::unexpected(Items.error());
                constexpr auto Count = static_cast<std::int64_t>(std::tuple_size_v<T>);
                Items->AsObject().emplace("maxItems", FJsonValue(Count));
                Items->AsObject().emplace("minItems", FJsonValue(Count));
                return std::move(*Items);
            }
            else if constexpr (IsSequence<T>)
                return SchemaItems<typename T::value_type>(Registry);
            else if constexpr (std::is_same_v<T, bool> || std::is_integral_v<T> || std::is_same_v<T, float> ||
                               std::is_same_v<T, double> || std::is_same_v<T, std::string> || IsByteString<T>)
                return ScalarSchema<T>();
            else if constexpr (std::is_same_v<T, std::monostate>)
            {
                FJsonValue::Object Schema;
                Schema.emplace("type", FJsonValue("null"));
                return FJsonValue(std::move(Schema));
            }
            else if constexpr (std::is_enum_v<T>)
                return SchemaJsonEnum(Registry, typeid(T));
            else if constexpr (std::is_class_v<T>)
                return SchemaJsonClass(Registry, typeid(T));
            else
                return std::unexpected(MakeJsonError(EJsonErrorCode::UnsupportedType, "", "type has no JSON conversion"));
        }

        template<class T>
        const FJsonPropertyCodec* JsonPropertyCodec()
        {
            static const FJsonPropertyCodec Codec{
                [](const void* Value, const TypeRegistry* Registry, const FJsonSerializeOptions& Options,
                   std::string_view Path) -> std::expected<FJsonValue, FJsonError>
                {
                    if (!Value)
                        return std::unexpected(MakeJsonError(EJsonErrorCode::TypeMismatch, Path, "JSON type does not match the target"));
                    return WriteJson(Registry, *static_cast<const T*>(Value), Options, Path, 0);
                },
                [](void* Value, const TypeRegistry* Registry, const FJsonValue& Json,
                   const FJsonDeserializeOptions& Options, std::string_view Path) -> std::expected<void, FJsonError>
                {
                    if (!Value)
                        return std::unexpected(MakeJsonError(EJsonErrorCode::TypeMismatch, Path, "JSON type does not match the target"));
                    if constexpr (!std::is_move_assignable_v<T>)
                        return std::unexpected(MakeJsonError(EJsonErrorCode::UnsupportedType, Path,
                                                             "JSON property type is not move assignable"));
                    else
                    {
                        auto Parsed = ReadJson<T>(Registry, Json, Options, Path, 0);
                        if (!Parsed)
                            return std::unexpected(Parsed.error());
                        *static_cast<T*>(Value) = std::move(*Parsed);
                        return {};
                    }
                },
                [](const TypeRegistry* Registry, std::string_view) -> FJsonValue
                {
                    auto Schema = SchemaFor<T>(Registry);
                    if (!Schema)
                    {
                        if (FSchemaState* State = SchemaState())
                        {
                            if (!State->Error)
                                State->Error = std::move(Schema.error());
                        }
                        return {};
                    }
                    return std::move(*Schema);
                },
                [](const std::any& Value, const TypeRegistry* Registry, const FJsonSerializeOptions& Options,
                   std::string_view Path, int Depth) -> std::expected<FJsonValue, FJsonError>
                {
                    if (const auto* Exact = std::any_cast<T>(&Value))
                        return WriteJson(Registry, *Exact, Options, Path, Depth);
                    if (const auto* ConstRef = std::any_cast<std::reference_wrapper<const T>>(&Value))
                        return WriteJson(Registry, ConstRef->get(), Options, Path, Depth);
                    if (const auto* Ref = std::any_cast<std::reference_wrapper<T>>(&Value))
                        return WriteJson(Registry, Ref->get(), Options, Path, Depth);
                    return std::unexpected(MakeJsonError(EJsonErrorCode::TypeMismatch, Path,
                                                         "stored property value has an unexpected type"));
                },
                [](const TypeRegistry* Registry, const FJsonValue& Value, const FJsonDeserializeOptions& Options,
                   std::string_view Path, int Depth) -> std::expected<std::any, FJsonError>
                {
                    auto Parsed = ReadJson<T>(Registry, Value, Options, Path, Depth);
                    if (!Parsed)
                        return std::unexpected(Parsed.error());
                    if constexpr (!std::is_copy_constructible_v<T>)
                        return std::unexpected(MakeJsonError(EJsonErrorCode::UnsupportedType, Path,
                                                             "JSON property type is not copyable"));
                    else
                        return std::any(std::move(*Parsed));
                },
                [](const std::any& Value) -> bool
                {
                    if constexpr (!TIsOptional<T>::value)
                    {
                        (void)Value;
                        return false;
                    }
                    else if (const auto* Exact = std::any_cast<T>(&Value))
                        return !Exact->has_value();
                    else if (const auto* ConstRef = std::any_cast<std::reference_wrapper<const T>>(&Value))
                        return !ConstRef->get().has_value();
                    else if (const auto* Ref = std::any_cast<std::reference_wrapper<T>>(&Value))
                        return !Ref->get().has_value();
                    else
                        return true;
                },
                TIsOptional<T>::value};
            return &Codec;
        }
    }

    template<class T>
    std::expected<FJsonValue, FJsonError> ToJson(const T& Value, const FJsonSerializeOptions& Options, std::string_view Path)
    {
        return Detail::WriteJson(nullptr, Value, Options, Path, 0);
    }

    template<class T>
    std::expected<FJsonValue, FJsonError> ToJson(const TypeRegistry& Registry, const T& Value,
                                                 const FJsonSerializeOptions& Options, std::string_view Path)
    {
        return Detail::WriteJson(&Registry, Value, Options, Path, 0);
    }

    template<class T>
    std::expected<T, FJsonError> FromJson(const FJsonValue& Value, const FJsonDeserializeOptions& Options, std::string_view Path)
    {
        return Detail::ReadJson<T>(nullptr, Value, Options, Path, 0);
    }

    template<class T>
    std::expected<T, FJsonError> FromJson(const TypeRegistry& Registry, const FJsonValue& Value,
                                          const FJsonDeserializeOptions& Options, std::string_view Path)
    {
        return Detail::ReadJson<T>(&Registry, Value, Options, Path, 0);
    }

    template<class T>
    std::expected<void, FJsonError> FromJsonInto(T& Target, const FJsonValue& Value, const FJsonDeserializeOptions& Options,
                                                 std::string_view Path)
    {
        if constexpr (!std::is_move_assignable_v<T>)
            return std::unexpected(Detail::MakeJsonError(EJsonErrorCode::UnsupportedType, Path,
                                                         "target type is not move assignable"));
        else
        {
            auto Parsed = FromJson<T>(Value, Options, Path);
            if (!Parsed)
                return std::unexpected(Parsed.error());
            Target = std::move(*Parsed);
            return {};
        }
    }

    template<class T>
    std::expected<void, FJsonError> FromJsonInto(const TypeRegistry& Registry, T& Target, const FJsonValue& Value,
                                                 const FJsonDeserializeOptions& Options, std::string_view Path)
    {
        if constexpr (!std::is_move_assignable_v<T>)
            return std::unexpected(Detail::MakeJsonError(EJsonErrorCode::UnsupportedType, Path,
                                                         "target type is not move assignable"));
        else
        {
            auto Parsed = FromJson<T>(Registry, Value, Options, Path);
            if (!Parsed)
                return std::unexpected(Parsed.error());
            Target = std::move(*Parsed);
            return {};
        }
    }

    template<class T>
    std::expected<FJsonValue, FJsonError> BuildJsonSchema()
    {
        Detail::FSchemaGuard Guard;
        auto Schema = Detail::SchemaFor<T>(nullptr);
        if (auto Error = Guard.Error())
            return std::unexpected(*Error);
        if (!Schema)
            return std::unexpected(Schema.error());
        Guard.Finish(*Schema);
        return std::move(*Schema);
    }

    template<class T>
    std::expected<FJsonValue, FJsonError> BuildJsonSchema(const TypeRegistry& Registry)
    {
        Detail::FSchemaGuard Guard;
        auto Schema = Detail::SchemaFor<T>(&Registry);
        if (auto Error = Guard.Error())
            return std::unexpected(*Error);
        if (!Schema)
            return std::unexpected(Schema.error());
        Guard.Finish(*Schema);
        return std::move(*Schema);
    }
}
