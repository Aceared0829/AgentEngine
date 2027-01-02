#include "Internal.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <typeindex>
#include <utility>
#include <variant>
#include <vector>

namespace AgentEngine::Interop::Detail
{
    enum class ClassArguments { Handles };

    template<class T>
    napi_value Integer(napi_env Env, const std::any& Value)
    {
        if constexpr (sizeof(T) <= 4)
        {
            napi_value JS;
            Check(napi_create_double(Env, static_cast<double>(std::any_cast<T>(Value)), &JS),
                  "napi_create_double");
            return JS;
        }
        else
        {
            napi_value JS;
            if constexpr (std::is_signed_v<T>)
                Check(napi_create_bigint_int64(Env, std::any_cast<T>(Value), &JS),
                      "napi_create_bigint_int64");
            else
                Check(napi_create_bigint_uint64(Env, std::any_cast<T>(Value), &JS),
                      "napi_create_bigint_uint64");
            return JS;
        }
    }

    template<class T>
    napi_value Floating(napi_env Env, const std::any& Value)
    {
        napi_value JS;
        if constexpr (std::is_same_v<T, long double>)
        {
            const long double Native = std::any_cast<T>(Value);
            const double Converted = static_cast<double>(Native);
            if (std::isfinite(Native) && !std::isfinite(Converted))
                throw Error("INVALID_VALUE", "long double result is outside the JS number range");
            Check(napi_create_double(Env, Converted, &JS), "napi_create_double");
        }
        else
            Check(napi_create_double(Env, static_cast<double>(std::any_cast<T>(Value)), &JS),
                  "napi_create_double");
        return JS;
    }

    napi_value ToJS(napi_env Env, Runtime& Runtime, const std::any& Value)
    {
        Runtime.RefreshTypesSnapshot();
        if (!Value.has_value())
            return Undefined(Env);
        if (Runtime.FastScalars)
        {
            const auto& Type = Value.type();
            if (Type == typeid(bool))
            {
                napi_value Result;
                Check(napi_get_boolean(Env, std::any_cast<bool>(Value), &Result), "napi_get_boolean");
                return Result;
            }
            if (Type == typeid(std::string))
                return String(Env, std::any_cast<const std::string&>(Value));
            if (Type == typeid(int))
                return Integer<int>(Env, Value);
            if (Type == typeid(unsigned int))
                return Integer<unsigned int>(Env, Value);
            if (Type == typeid(long))
                return Integer<long>(Env, Value);
            if (Type == typeid(unsigned long))
                return Integer<unsigned long>(Env, Value);
            if (Type == typeid(long long))
                return Integer<long long>(Env, Value);
            if (Type == typeid(unsigned long long))
                return Integer<unsigned long long>(Env, Value);
            if (Type == typeid(float))
                return Floating<float>(Env, Value);
            if (Type == typeid(double))
                return Floating<double>(Env, Value);
            if (Type == typeid(long double))
                return Floating<long double>(Env, Value);
        }
        if (const auto* Descriptor = Runtime.Types().FindDescriptor(Value.type()))
        {
            switch (Descriptor->Kind)
            {
                case ValueKind::Optional:
                    if (!Descriptor->HasValue(Value))
                        return Undefined(Env);
                    return ToJS(Env, Runtime, Descriptor->GetValue(Value));
                case ValueKind::Sequence:
                case ValueKind::FixedArray:
                {
                    const auto Elements = Descriptor->GetSequence(Value);
                    napi_value Result;
                    Check(napi_create_array_with_length(Env, Elements.size(), &Result),
                          "napi_create_array_with_length");
                    for (std::size_t Index = 0; Index < Elements.size(); ++Index)
                        Check(napi_set_element(Env, Result, static_cast<std::uint32_t>(Index),
                                               ToJS(Env, Runtime, Elements[Index])),
                              "napi_set_element");
                    return Result;
                }
                case ValueKind::Map:
                {
                    const auto Entries = Descriptor->GetMap(Value);
                    napi_value Result = NewGlobalInstance(Env, "Map");
                    napi_value Setter = GetProperty(Env, Result, "set");
                    for (const auto& [EntryKey, EntryValue] : Entries)
                    {
                        napi_value Args[2] = {ToJS(Env, Runtime, EntryKey),
                                              ToJS(Env, Runtime, EntryValue)};
                        Check(napi_call_function(Env, Result, Setter, 2, Args, nullptr),
                              "Map.prototype.set");
                    }
                    return Result;
                }
                case ValueKind::Set:
                {
                    const auto Elements = Descriptor->GetSet(Value);
                    napi_value Result = NewGlobalInstance(Env, "Set");
                    napi_value Adder = GetProperty(Env, Result, "add");
                    for (const auto& Element : Elements)
                    {
                        napi_value Arg = ToJS(Env, Runtime, Element);
                        Check(napi_call_function(Env, Result, Adder, 1, &Arg, nullptr),
                              "Set.prototype.add");
                    }
                    return Result;
                }
                case ValueKind::Bytes:
                {
                    const std::span<const std::byte> Bytes = Descriptor->GetBytes(Value);
                    napi_value ArrayBuffer = nullptr;
                    void* Buffer = nullptr;
                    Check(napi_create_arraybuffer(Env, Bytes.size(), &Buffer, &ArrayBuffer),
                          "napi_create_arraybuffer");
                    if (!Bytes.empty())
                    {
                        if (!Buffer)
                            throw std::runtime_error("napi_create_arraybuffer returned no storage");
                        std::memcpy(Buffer, Bytes.data(), Bytes.size());
                    }
                    napi_value Result = nullptr;
                    Check(napi_create_typedarray(Env, napi_uint8_array, Bytes.size(), ArrayBuffer, 0,
                                                 &Result),
                          "napi_create_typedarray");
                    return Result;
                }
                case ValueKind::Variant:
                {
                    const std::size_t Index = Descriptor->GetVariantIndex(Value);
                    if (Index >= Descriptor->Alternatives.size())
                        throw std::runtime_error("Variant index is outside descriptor alternatives");
                    return ToJS(Env, Runtime, Descriptor->GetVariantValue(Value));
                }
                default:
                    throw std::runtime_error("Unknown value descriptor kind in Interop conversion");
            }
        }
        if (const auto* Native = std::any_cast<NativeDelegate>(&Value))
            return WrapDelegate(Env, Runtime, *Native);
        if (const auto* State = std::any_cast<FDelegateStateRef>(&Value))
            return WrapDelegate(Env, Runtime, NativeDelegate{State->State, State->Type});
        if (const auto* Object = std::any_cast<NativeObject>(&Value))
            return Object->Pointer ? WrapObject(Env, Runtime, *Object) : Null(Env);
        if (const auto* Info = FindType(Runtime, Value.type()); Info)
        {
            if (Info->Kind == TypeKind::Enum)
            {
                auto Name = Runtime.Types().Types().EnumToString(Value);
                if (!Name)
                    throw std::runtime_error(ReflectionMessage(Name.error()));
                return String(Env, *Name);
            }
            if (Info->Kind == TypeKind::Struct)
            {
                const auto* Export = FindExport(Runtime, Info);
                if (!Export)
                    throw std::runtime_error("Missing struct export description");
                napi_value Result;
                Check(napi_create_object(Env, &Result), "napi_create_object");
                for (const auto& Property : Export->Properties)
                {
                    if (!Property.Read)
                        throw std::runtime_error("Missing struct field reader");
                    SetProperty(Env, Result, Property.Name,
                                ToJS(Env, Runtime, Property.Read(Value)));
                }
                return Result;
            }
            throw std::runtime_error("Class results must be normalized to NativeObject");
        }
        if (Value.type() == typeid(bool))
        {
            napi_value Result;
            Check(napi_get_boolean(Env, std::any_cast<bool>(Value), &Result), "napi_get_boolean");
            return Result;
        }
        if (Value.type() == typeid(std::string))
            return String(Env, std::any_cast<const std::string&>(Value));

#define AGENT_TO_JS_INTEGER(T) \
        if (Value.type() == typeid(T)) return Integer<T>(Env, Value);
        AGENT_TO_JS_INTEGER(char)
        AGENT_TO_JS_INTEGER(signed char)
        AGENT_TO_JS_INTEGER(unsigned char)
        AGENT_TO_JS_INTEGER(wchar_t)
        AGENT_TO_JS_INTEGER(char16_t)
        AGENT_TO_JS_INTEGER(char32_t)
        AGENT_TO_JS_INTEGER(char8_t)
        AGENT_TO_JS_INTEGER(short)
        AGENT_TO_JS_INTEGER(unsigned short)
        AGENT_TO_JS_INTEGER(int)
        AGENT_TO_JS_INTEGER(unsigned int)
        AGENT_TO_JS_INTEGER(long)
        AGENT_TO_JS_INTEGER(unsigned long)
        AGENT_TO_JS_INTEGER(long long)
        AGENT_TO_JS_INTEGER(unsigned long long)
#undef AGENT_TO_JS_INTEGER

        if (Value.type() == typeid(float))
            return Floating<float>(Env, Value);
        if (Value.type() == typeid(double))
            return Floating<double>(Env, Value);
        if (Value.type() == typeid(long double))
            return Floating<long double>(Env, Value);
        throw std::runtime_error("Unsupported native result type in Interop conversion");
    }

    template<class T>
    std::any ToInteger(napi_env Env, napi_value Value)
    {
        if (KindOf(Env, Value) != napi_number)
            throw std::runtime_error("Integer arguments must be numbers");
        double Number = 0;
        Check(napi_get_value_double(Env, Value, &Number), "napi_get_value_double");
        if (!std::isfinite(Number) || std::trunc(Number) != Number ||
            static_cast<long double>(Number) < static_cast<long double>(std::numeric_limits<T>::min()) ||
            static_cast<long double>(Number) > static_cast<long double>(std::numeric_limits<T>::max()))
            throw std::runtime_error("Integer argument is outside the target range");
        return static_cast<T>(Number);
    }

    template<class T>
    std::any ToBigInt(napi_env Env, napi_value Value)
    {
        if (KindOf(Env, Value) != napi_bigint)
            throw std::runtime_error("64-bit integer arguments must be bigint values");
        bool Lossless = false;
        if constexpr (std::is_signed_v<T>)
        {
            std::int64_t Number = 0;
            Check(napi_get_value_bigint_int64(Env, Value, &Number, &Lossless),
                  "napi_get_value_bigint_int64");
            if (!Lossless || Number < std::numeric_limits<T>::min() || Number > std::numeric_limits<T>::max())
                throw std::runtime_error("Bigint argument is outside the target range");
            return static_cast<T>(Number);
        }
        else
        {
            std::uint64_t Number = 0;
            Check(napi_get_value_bigint_uint64(Env, Value, &Number, &Lossless),
                  "napi_get_value_bigint_uint64");
            if (!Lossless || Number < std::numeric_limits<T>::min() || Number > std::numeric_limits<T>::max())
                throw std::runtime_error("Bigint argument is outside the target range");
            return static_cast<T>(Number);
        }
    }

    template<class T>
    std::any ToFloating(napi_env Env, napi_value Value)
    {
        if (KindOf(Env, Value) != napi_number)
            throw std::runtime_error("Floating-point arguments must be numbers");
        double Number = 0;
        Check(napi_get_value_double(Env, Value, &Number), "napi_get_value_double");
        if (!std::isfinite(Number))
            throw std::runtime_error("Non-finite floating-point arguments are not supported");
        T Converted = static_cast<T>(Number);
        if (!std::isfinite(Converted))
            throw std::runtime_error("Floating-point argument is outside the target range");
        return Converted;
    }

    std::any ToNative(napi_env Env, Runtime& Runtime, napi_value Value, std::type_index Type,
                      std::vector<std::shared_ptr<DynamicObject>>* Lifetimes,
                      std::vector<std::shared_ptr<BorrowScope>>* BorrowScopes,
                      std::vector<std::shared_ptr<AgentEngine::FByteBuffer>>* ByteLifetimes);
    std::any ToNativeWithContext(napi_env Env, Runtime& Runtime, napi_value Value, std::type_index Type,
                                 std::string_view Context,
                                 std::vector<std::shared_ptr<DynamicObject>>* Lifetimes,
                                 std::vector<std::shared_ptr<BorrowScope>>* BorrowScopes,
                                 std::vector<std::shared_ptr<AgentEngine::FByteBuffer>>* ByteLifetimes);

    std::any ToNativeClass(napi_env Env, Runtime& Runtime, napi_value Value, std::type_index Type,
                           std::vector<std::shared_ptr<DynamicObject>>* Lifetimes,
                           std::vector<std::shared_ptr<BorrowScope>>* BorrowScopes)
    {
        if (IsNull(Env, Value))
            return NativeObject{nullptr, Type, true};
        if (KindOf(Env, Value) != napi_object)
            throw Error("INVALID_VALUE", "Class object expected");
        ObjectRecord* Record = UnwrapTyped<ObjectRecord>(Env, Value);
        if (!Record)
            throw Error("INVALID_VALUE", "Invalid class object");
        if (Record->Disposed || !Record->Native.Pointer)
            throw Error("DISPOSED_OBJECT", "Disposed class object");
        if (Record->Borrow)
        {
            if (Lifetimes)
                throw Error("INVALID_VALUE",
                            "Temporary borrowed object from a cross-thread override cannot be passed to an async call");
            {
                std::lock_guard Lock(Record->Borrow->Mutex);
                if (!Record->Borrow->Valid)
                    throw Error("DISPOSED_OBJECT", "Disposed class object");
            }
            if (BorrowScopes)
                BorrowScopes->push_back(Record->Borrow);
        }
        NativeObject Result = Record->Native;
        if (Result.Type != Type)
        {
            auto Upcast = Runtime.Types().Types().Upcast(Result.Type, Result.Pointer, Result.ReadOnly, Type);
            if (!Upcast)
                throw Error("INVALID_VALUE", "Class object type mismatch");
            Result.Pointer = Upcast->Address();
            Result.Type = Type;
        }
        Result.Owned.reset();
        Result.Lifetime = Record->Owned;
        if (Lifetimes && Record->Owned)
            Lifetimes->push_back(Record->Owned);
        return Result;
    }

    std::any ToNativeRef(napi_env Env, Runtime& Runtime, napi_value Value, const ValueRef& Ref,
                         std::vector<std::shared_ptr<DynamicObject>>* Lifetimes,
                         std::vector<std::shared_ptr<BorrowScope>>* BorrowScopes,
                         std::vector<std::shared_ptr<AgentEngine::FByteBuffer>>* ByteLifetimes)
    {
        if (Ref.ClassHandle)
            return ToNativeClass(Env, Runtime, Value, Ref.Type, Lifetimes, BorrowScopes);
        return ToNative(Env, Runtime, Value, Ref.Type, Lifetimes, BorrowScopes, ByteLifetimes);
    }

    std::string QualifyPath(std::string_view Path, const std::exception& ConversionError)
    {
        const std::string Message = ConversionError.what();
        if (!Message.empty() && Message.front() == '[')
            return std::string(Path) + Message;
        return std::string(Path) + ": " + Message;
    }

    std::string EscapeKey(std::string_view Text)
    {
        static constexpr char Hex[] = "0123456789abcdef";
        std::string Result;
        Result.reserve(Text.size());
        for (unsigned char Character : Text)
        {
            switch (Character)
            {
                case '\\': Result += "\\\\"; break;
                case '[': Result += "\\["; break;
                case ']': Result += "\\]"; break;
                case '\n': Result += "\\n"; break;
                case '\r': Result += "\\r"; break;
                case '\t': Result += "\\t"; break;
                default:
                    if (Character < 0x20 || Character == 0x7f)
                    {
                        Result += "\\u00";
                        Result.push_back(Hex[Character >> 4]);
                        Result.push_back(Hex[Character & 0x0f]);
                    }
                    else
                        Result.push_back(static_cast<char>(Character));
                    break;
            }
        }
        return Result;
    }

    std::string FormatNumberKey(double Value)
    {
        std::array<char, 64> Buffer{};
        const auto [End, Error] = std::to_chars(Buffer.data(), Buffer.data() + Buffer.size(),
                                                Value, std::chars_format::general);
        if (Error == std::errc{} && End != Buffer.data())
            return std::string(Buffer.data(), End);
        return "key";
    }

    std::string DescribeJsKey(napi_env Env, napi_value Value, std::uint32_t Index)
    {
        switch (KindOf(Env, Value))
        {
            case napi_string:
                return EscapeKey(GetString(Env, Value));
            case napi_number:
            {
                double Number = 0;
                if (napi_get_value_double(Env, Value, &Number) == napi_ok)
                    return FormatNumberKey(Number);
                break;
            }
            case napi_boolean:
            {
                bool Boolean = false;
                if (napi_get_value_bool(Env, Value, &Boolean) == napi_ok)
                    return Boolean ? "true" : "false";
                break;
            }
            case napi_bigint:
            {
                std::int64_t Signed = 0;
                bool Lossless = false;
                if (napi_get_value_bigint_int64(Env, Value, &Signed, &Lossless) == napi_ok && Lossless)
                    return std::to_string(Signed);
                std::uint64_t Unsigned = 0;
                if (napi_get_value_bigint_uint64(Env, Value, &Unsigned, &Lossless) == napi_ok && Lossless)
                    return std::to_string(Unsigned);
                break;
            }
            default:
                break;
        }
        return std::to_string(Index);
    }

    template<class ConvertValue, class BuildContext>
    std::any WithLazyContext(ConvertValue&& Convert, BuildContext&& Build, bool bQualify)
    {
        try
        {
            return Convert();
        }
        catch (const JsErrorPending&)
        {
            throw;
        }
        catch (const Error& ConversionError)
        {
            if (ConversionError.Code != "INVALID_VALUE" && ConversionError.Code != "DISPOSED_OBJECT")
                throw;
            std::string Context = Build();
            std::string Message = ConversionError.what();
            if (bQualify && !Message.empty() && Message.front() == '[')
                throw Error(ConversionError.Code, Context + Message);
            throw Error(ConversionError.Code, Context + ": " + Message);
        }
        catch (const std::exception& ConversionError)
        {
            std::string Context = Build();
            std::string Message = ConversionError.what();
            if (bQualify && !Message.empty() && Message.front() == '[')
                throw Error("INVALID_VALUE", Context + Message);
            throw Error("INVALID_VALUE", Context + ": " + Message);
        }
    }

    std::string DescribeKey(const std::any& Key, std::uint32_t Index)
    {
        if (const auto* Text = std::any_cast<std::string>(&Key))
            return EscapeKey(*Text);
        if (const auto* Value = std::any_cast<bool>(&Key))
            return *Value ? "true" : "false";
        if (const auto* Value = std::any_cast<char>(&Key))
            return std::to_string(static_cast<int>(*Value));
        if (const auto* Value = std::any_cast<signed char>(&Key))
            return std::to_string(static_cast<int>(*Value));
        if (const auto* Value = std::any_cast<unsigned char>(&Key))
            return std::to_string(static_cast<unsigned>(*Value));
        if (const auto* Value = std::any_cast<short>(&Key))
            return std::to_string(static_cast<int>(*Value));
        if (const auto* Value = std::any_cast<unsigned short>(&Key))
            return std::to_string(static_cast<unsigned>(*Value));
        if (const auto* Value = std::any_cast<wchar_t>(&Key))
            return std::to_string(static_cast<long long>(*Value));
        if (const auto* Value = std::any_cast<char16_t>(&Key))
            return std::to_string(static_cast<unsigned long long>(*Value));
        if (const auto* Value = std::any_cast<char32_t>(&Key))
            return std::to_string(static_cast<unsigned long long>(*Value));
        if (const auto* Value = std::any_cast<char8_t>(&Key))
            return std::to_string(static_cast<unsigned long long>(*Value));
        if (const auto* Value = std::any_cast<int>(&Key))
            return std::to_string(*Value);
        if (const auto* Value = std::any_cast<unsigned>(&Key))
            return std::to_string(*Value);
        if (const auto* Value = std::any_cast<long>(&Key))
            return std::to_string(*Value);
        if (const auto* Value = std::any_cast<unsigned long>(&Key))
            return std::to_string(*Value);
        if (const auto* Value = std::any_cast<long long>(&Key))
            return std::to_string(*Value);
        if (const auto* Value = std::any_cast<unsigned long long>(&Key))
            return std::to_string(*Value);
        if (const auto* Value = std::any_cast<double>(&Key))
            return FormatNumberKey(*Value);
        if (const auto* Value = std::any_cast<float>(&Key))
            return FormatNumberKey(static_cast<double>(*Value));
        return std::to_string(Index);
    }

    std::any ToNativeImpl(napi_env Env, Runtime& Runtime, napi_value Value, std::type_index Type,
                          std::vector<std::shared_ptr<DynamicObject>>* Lifetimes,
                          std::vector<std::shared_ptr<BorrowScope>>* BorrowScopes,
                          std::vector<std::shared_ptr<AgentEngine::FByteBuffer>>* ByteLifetimes)
    {
        if (Type == typeid(void))
            throw std::runtime_error("Cannot convert a JS value to void");
        if (Type == typeid(AgentEngine::FCancellationToken))
            return ConvertCancellationArgument(Env, Runtime, Value);
        if (Runtime.FastScalars)
        {
            if (Type == typeid(bool))
            {
                bool Result = false;
                Check(napi_get_value_bool(Env, Value, &Result), "napi_get_value_bool");
                return Result;
            }
            if (Type == typeid(std::string))
                return GetString(Env, Value);
            if (Type == typeid(int))
                return ToInteger<int>(Env, Value);
            if (Type == typeid(unsigned int))
                return ToInteger<unsigned int>(Env, Value);
            if (Type == typeid(long))
            {
                if constexpr (sizeof(long) <= 4)
                    return ToInteger<long>(Env, Value);
                else
                    return ToBigInt<long>(Env, Value);
            }
            if (Type == typeid(unsigned long))
            {
                if constexpr (sizeof(unsigned long) <= 4)
                    return ToInteger<unsigned long>(Env, Value);
                else
                    return ToBigInt<unsigned long>(Env, Value);
            }
            if (Type == typeid(long long))
                return ToBigInt<long long>(Env, Value);
            if (Type == typeid(unsigned long long))
                return ToBigInt<unsigned long long>(Env, Value);
            if (Type == typeid(float))
                return ToFloating<float>(Env, Value);
            if (Type == typeid(double))
                return ToFloating<double>(Env, Value);
            if (Type == typeid(long double))
                return ToFloating<long double>(Env, Value);
        }

        if (const auto* Delegate = Runtime.Types().FindDelegate(Type))
            return ToNativeDelegate(Env, Runtime, Value, *Delegate);
        if (const auto* Descriptor = Runtime.Types().FindDescriptor(Type))
        {
            switch (Descriptor->Kind)
            {
                case ValueKind::Optional:
                    if (IsUndefined(Env, Value))
                        return Descriptor->MakeNone();
                    return Descriptor->MakeSome(ToNativeRef(Env, Runtime, Value, Descriptor->Element, Lifetimes, BorrowScopes, ByteLifetimes));
                case ValueKind::Sequence:
                case ValueKind::FixedArray:
                {
                    bool bArray = false;
                    Check(napi_is_array(Env, Value, &bArray), "napi_is_array");
                    if (!bArray)
                        throw std::runtime_error(Descriptor->Kind == ValueKind::FixedArray
                                                     ? "Fixed-array arguments must be JS arrays"
                                                     : "Sequence arguments must be JS arrays");
                    std::uint32_t Length = 0;
                    Check(napi_get_array_length(Env, Value, &Length), "napi_get_array_length");
                    if (Descriptor->Kind == ValueKind::FixedArray &&
                        Length != Descriptor->FixedSize)
                        throw std::runtime_error("Fixed-array argument length mismatch");
                    std::vector<std::any> Elements;
                    Elements.reserve(Length);
                    for (std::uint32_t Index = 0; Index < Length; ++Index)
                    {
                        napi_value Element;
                        Check(napi_get_element(Env, Value, Index, &Element), "napi_get_element");
                        Elements.push_back(WithLazyContext(
                            [&] { return ToNativeRef(Env, Runtime, Element, Descriptor->Element, Lifetimes, BorrowScopes, ByteLifetimes); },
                            [&] { return "[" + std::to_string(Index) + "]"; }, true));
                    }
                    return Descriptor->MakeSequence(Elements);
                }
                case ValueKind::Map:
                {
                    if (!IsInstanceOf(Env, Value, "Map"))
                        throw std::runtime_error("Map arguments must be JS Map values");
                    napi_value Entries = ArrayFrom(Env, Value);
                    std::uint32_t Length = 0;
                    Check(napi_get_array_length(Env, Entries, &Length), "napi_get_array_length");
                    std::vector<std::pair<std::any, std::any>> Pairs;
                    Pairs.reserve(Length);
                    for (std::uint32_t Index = 0; Index < Length; ++Index)
                    {
                        napi_value Entry;
                        Check(napi_get_element(Env, Entries, Index, &Entry), "napi_get_element");
                        napi_value Key;
                        napi_value MapValue;
                        Check(napi_get_element(Env, Entry, 0, &Key), "napi_get_element");
                        Check(napi_get_element(Env, Entry, 1, &MapValue), "napi_get_element");
                        std::any ConvertedKey = WithLazyContext(
                            [&] { return ToNativeRef(Env, Runtime, Key, Descriptor->Key, Lifetimes, BorrowScopes, ByteLifetimes); },
                            [&] { return "[" + DescribeJsKey(Env, Key, Index) + "]"; }, true);
                        std::any ConvertedValue = WithLazyContext(
                            [&] { return ToNativeRef(Env, Runtime, MapValue, Descriptor->Value, Lifetimes, BorrowScopes, ByteLifetimes); },
                            [&] { return "[" + DescribeKey(ConvertedKey, Index) + "]"; }, true);
                        Pairs.emplace_back(std::move(ConvertedKey), std::move(ConvertedValue));
                    }
                    return Descriptor->MakeMap(Pairs);
                }
                case ValueKind::Set:
                {
                    if (!IsInstanceOf(Env, Value, "Set"))
                        throw std::runtime_error("Set arguments must be JS Set values");
                    napi_value Values = ArrayFrom(Env, Value);
                    std::uint32_t Length = 0;
                    Check(napi_get_array_length(Env, Values, &Length), "napi_get_array_length");
                    std::vector<std::any> Elements;
                    Elements.reserve(Length);
                    for (std::uint32_t Index = 0; Index < Length; ++Index)
                    {
                        napi_value Element;
                        Check(napi_get_element(Env, Values, Index, &Element), "napi_get_element");
                        Elements.push_back(WithLazyContext(
                            [&] { return ToNativeRef(Env, Runtime, Element, Descriptor->Element, Lifetimes, BorrowScopes, ByteLifetimes); },
                            [&] { return "[" + std::to_string(Index) + "]"; }, true));
                    }
                    return Descriptor->MakeSet(Elements);
                }
                case ValueKind::Bytes:
                {
                    bool bTypedArray = false;
                    Check(napi_is_typedarray(Env, Value, &bTypedArray), "napi_is_typedarray");
                    if (!bTypedArray)
                        throw std::runtime_error("Byte buffer arguments must be Uint8Array values");
                    napi_typedarray_type ArrayType = napi_uint8_array;
                    std::size_t Length = 0;
                    void* Data = nullptr;
                    napi_value ArrayBuffer = nullptr;
                    std::size_t ByteOffset = 0;
                    const napi_status InfoStatus = napi_get_typedarray_info(
                        Env, Value, &ArrayType, &Length, &Data, &ArrayBuffer, &ByteOffset);
                    if (InfoStatus == napi_pending_exception)
                    {
                        // QuickJS 对 detached Uint8Array 抛 TypeError；统一按 INVALID_VALUE 处理。
                        ClearPendingException(Env);
                        throw Error("INVALID_VALUE",
                                    "Byte buffer arguments must not use a detached ArrayBuffer");
                    }
                    Check(InfoStatus, "napi_get_typedarray_info");
                    if (ArrayType != napi_uint8_array)
                        throw std::runtime_error("Byte buffer arguments must be Uint8Array values");
                    if (!ArrayBuffer)
                        throw Error("INVALID_VALUE", "Byte buffer arguments must use an ArrayBuffer");
                    bool bDetached = false;
                    Check(napi_is_detached_arraybuffer(Env, ArrayBuffer, &bDetached),
                          "napi_is_detached_arraybuffer");
                    if (bDetached)
                        throw Error("INVALID_VALUE",
                                    "Byte buffer arguments must not use a detached ArrayBuffer");
                    if (!Data && Length != 0)
                        throw Error("INVALID_VALUE", "Byte buffer storage is unavailable");
                    std::span<const std::byte> Bytes(static_cast<const std::byte*>(Data), Length);
                    if (Descriptor->bBytesView && ByteLifetimes)
                    {
                        auto Copy = std::make_shared<AgentEngine::FByteBuffer>(Bytes);
                        ByteLifetimes->push_back(Copy);
                        Bytes = Copy->Span();
                    }
                    return Descriptor->MakeBytes(Bytes);
                }
                case ValueKind::Variant:
                {
                    std::string LastError;
                    for (std::size_t Index = 0; Index < Descriptor->Alternatives.size(); ++Index)
                    {
                        const ValueRef& Alternative = Descriptor->Alternatives[Index];
                        std::vector<std::shared_ptr<DynamicObject>> LocalLifetimes;
                        std::vector<std::shared_ptr<BorrowScope>> LocalBorrows;
                        std::vector<std::shared_ptr<AgentEngine::FByteBuffer>> LocalBytes;
                        auto* AttemptLifetimes = Lifetimes ? &LocalLifetimes : nullptr;
                        auto* AttemptBorrows = BorrowScopes ? &LocalBorrows : nullptr;
                        auto* AttemptBytes = ByteLifetimes ? &LocalBytes : nullptr;
                        std::any AlternativeValue;
                        bool bMatched = false;
                        try
                        {
                            if (Alternative.Type == typeid(std::monostate) && !Alternative.ClassHandle)
                            {
                                if (!IsUndefined(Env, Value))
                                    throw std::runtime_error("std::monostate alternative requires undefined");
                            }
                            else
                            {
                                AlternativeValue = ToNativeRef(Env, Runtime, Value, Alternative,
                                                               AttemptLifetimes, AttemptBorrows,
                                                               AttemptBytes);
                            }
                            bMatched = true;
                        }
                        catch (const JsErrorPending&)
                        {
                            throw;
                        }
                        catch (const Error& ConversionError)
                        {
                            if (ConversionError.Code != "INVALID_VALUE")
                                throw;
                            if (HasPendingException(Env))
                                throw JsErrorPending{};
                            LastError = ConversionError.what();
                        }
                        catch (const std::exception& ConversionError)
                        {
                            if (HasPendingException(Env))
                                throw JsErrorPending{};
                            LastError = ConversionError.what();
                        }
                        if (!bMatched)
                            continue;
                        if (Lifetimes)
                            Lifetimes->insert(Lifetimes->end(), LocalLifetimes.begin(), LocalLifetimes.end());
                        if (BorrowScopes)
                            BorrowScopes->insert(BorrowScopes->end(), LocalBorrows.begin(), LocalBorrows.end());
                        if (ByteLifetimes)
                            ByteLifetimes->insert(ByteLifetimes->end(), LocalBytes.begin(), LocalBytes.end());
                        return Descriptor->MakeVariant(Index, AlternativeValue);
                    }
                    throw std::runtime_error("No matching variant alternative" +
                                             (LastError.empty() ? std::string() : ": " + LastError));
                }
                default:
                    throw std::runtime_error("Unknown value descriptor kind in Interop conversion");
            }
        }

        // Function/Method descriptions erase pointer/reference spellings to typeid(T).
        // Constructor descriptions retain storage spellings; both arrive here as NativeObject.
        if (const auto* Info = FindType(Runtime, Type); Info && Info->Kind == TypeKind::Class)
            return ToNativeClass(Env, Runtime, Value, Type, Lifetimes, BorrowScopes);
        if (Type == typeid(bool))
        {
            bool Result = false;
            Check(napi_get_value_bool(Env, Value, &Result), "napi_get_value_bool");
            return Result;
        }
        if (Type == typeid(std::string))
            return GetString(Env, Value);

        if (const auto* Info = FindType(Runtime, Type); Info && Info->Kind == TypeKind::Enum)
        {
            if (KindOf(Env, Value) != napi_string)
                throw std::runtime_error("Enum arguments must be strings");
            const auto Name = GetString(Env, Value);
            auto Result = Runtime.Types().Types().EnumFromString(Info->Name, Name);
            if (!Result)
                throw std::runtime_error("Unknown enum name '" + Name + "'");
            return std::move(*Result);
        }
        if (const auto* Info = FindType(Runtime, Type); Info && Info->Kind == TypeKind::Struct)
        {
            const auto* Export = FindExport(Runtime, Info);
            if (!Export || !Export->Construct)
                throw std::runtime_error("Struct '" + Info->Name + "' has no value factory");
            if (!IsPlainObject(Env, Value))
                throw std::runtime_error("Struct arguments must be plain objects");
            auto Keys = OwnKeys(Env, Value);
            std::set<std::string, std::less<>> Known;
            for (const auto& Key : Keys)
            {
                if (std::ranges::none_of(Export->Properties,
                                         [&](const Property& P) { return P.Name == Key; }))
                    throw std::runtime_error("Unknown field '" + Key + "' for struct '" + Info->Name + "'");
                Known.insert(Key);
            }
            if (Known.size() != Export->Properties.size())
                throw std::runtime_error("Missing field for struct '" + Info->Name + "'");
            std::vector<std::any> Fields;
            Fields.reserve(Export->Properties.size());
            for (const auto& Property : Export->Properties)
            {
                if (!HasOwn(Env, Value, Property.Name))
                    throw std::runtime_error("Missing field '" + Property.Name + "' for struct '" + Info->Name + "'");
                const auto* Native = Property.NativeProperty;
                if (!Native)
                    throw std::runtime_error("Missing native field description for '" + Property.Name + "'");
                Fields.push_back(WithLazyContext(
                    [&] { return ToNative(Env, Runtime, GetProperty(Env, Value, Property.Name), Native->ValueType, Lifetimes, BorrowScopes, ByteLifetimes); },
                    [&] { return "field " + Info->Name + "." + Property.Name; }, false));
            }
            return Export->Construct(Fields);
        }

#define AGENT_TO_NATIVE_INTEGER(T) \
        if (Type == typeid(T)) { if constexpr (sizeof(T) <= 4) return ToInteger<T>(Env, Value); else return ToBigInt<T>(Env, Value); }
        AGENT_TO_NATIVE_INTEGER(char)
        AGENT_TO_NATIVE_INTEGER(signed char)
        AGENT_TO_NATIVE_INTEGER(unsigned char)
        AGENT_TO_NATIVE_INTEGER(wchar_t)
        AGENT_TO_NATIVE_INTEGER(char16_t)
        AGENT_TO_NATIVE_INTEGER(char32_t)
        AGENT_TO_NATIVE_INTEGER(char8_t)
        AGENT_TO_NATIVE_INTEGER(short)
        AGENT_TO_NATIVE_INTEGER(unsigned short)
        AGENT_TO_NATIVE_INTEGER(int)
        AGENT_TO_NATIVE_INTEGER(unsigned int)
        AGENT_TO_NATIVE_INTEGER(long)
        AGENT_TO_NATIVE_INTEGER(unsigned long)
        AGENT_TO_NATIVE_INTEGER(long long)
        AGENT_TO_NATIVE_INTEGER(unsigned long long)
#undef AGENT_TO_NATIVE_INTEGER
        if (Type == typeid(float)) return ToFloating<float>(Env, Value);
        if (Type == typeid(double)) return ToFloating<double>(Env, Value);
        if (Type == typeid(long double)) return ToFloating<long double>(Env, Value);

        // 仅未登记的指针/引用存储类型走 NativeObject；标量错误输入不能被误当成对象重载。
        if (KindOf(Env, Value) == napi_object && !IsNull(Env, Value))
        {
            ObjectRecord* Record = UnwrapTyped<ObjectRecord>(Env, Value);
            if (Record && !Record->Disposed && Record->Native.Pointer)
            {
                if (Record->Borrow)
                {
                    if (Lifetimes)
                        throw Error("INVALID_VALUE",
                                    "Temporary borrowed object from a cross-thread override cannot be passed to an async call");
                    {
                        std::lock_guard Lock(Record->Borrow->Mutex);
                        if (!Record->Borrow->Valid)
                            throw Error("DISPOSED_OBJECT", "Disposed class object");
                    }
                    if (BorrowScopes)
                        BorrowScopes->push_back(Record->Borrow);
                }
                NativeObject Result = Record->Native;
                Result.Owned.reset();
                Result.Lifetime = Record->Owned;
                if (Lifetimes && Record->Owned)
                    Lifetimes->push_back(Record->Owned);
                return Result;
            }
        }
        if (IsNull(Env, Value) && !FindType(Runtime, Type))
            return NativeObject{nullptr, typeid(void), true};
        throw std::runtime_error("Unsupported native parameter type in Interop conversion");
    }

    std::any ToNative(napi_env Env, Runtime& Runtime, napi_value Value, std::type_index Type,
                      std::vector<std::shared_ptr<DynamicObject>>* Lifetimes,
                      std::vector<std::shared_ptr<BorrowScope>>* BorrowScopes,
                      std::vector<std::shared_ptr<AgentEngine::FByteBuffer>>* ByteLifetimes)
    {
        Runtime.RefreshTypesSnapshot();
        try
        {
            return ToNativeImpl(Env, Runtime, Value, Type, Lifetimes, BorrowScopes, ByteLifetimes);
        }
        catch (const JsErrorPending&)
        {
            throw;
        }
        catch (const Error&)
        {
            throw;
        }
        catch (const std::exception& ConversionError)
        {
            throw Error("INVALID_VALUE", ConversionError.what());
        }
    }

    std::any ToNativeWithContext(napi_env Env, Runtime& Runtime, napi_value Value, std::type_index Type,
                                 std::string_view Context,
                                 std::vector<std::shared_ptr<DynamicObject>>* Lifetimes,
                                 std::vector<std::shared_ptr<BorrowScope>>* BorrowScopes,
                                 std::vector<std::shared_ptr<AgentEngine::FByteBuffer>>* ByteLifetimes)
    {
        try
        {
            return ToNative(Env, Runtime, Value, Type, Lifetimes, BorrowScopes, ByteLifetimes);
        }
        catch (const Error& ConversionError)
        {
            if (ConversionError.Code != "INVALID_VALUE" && ConversionError.Code != "DISPOSED_OBJECT")
                throw;
            throw Error(ConversionError.Code, std::string(Context) + ": " + ConversionError.what());
        }
    }

    ConvertedArguments ConvertArguments(napi_env Env, Runtime& Runtime,
                                        std::span<const std::type_index> Types,
                                        std::size_t Count, napi_value* Values,
                                        std::span<const std::string> Names,
                                        bool bRetainLifetimes)
    {
        Runtime.RefreshTypesSnapshot();
        std::vector<CancellationBridge> Bridges;
        std::vector<CancellationBridge>* Previous = CurrentCancellationBridges;
        CurrentCancellationBridges = &Bridges;
        struct RestoreBridges
        {
            std::vector<CancellationBridge>*& Slot;
            std::vector<CancellationBridge>* Previous;
            ~RestoreBridges() { Slot = Previous; }
        } Restore{CurrentCancellationBridges, Previous};
        ConvertedArguments Result;
        Result.Count = Count;
        auto* Lifetimes = bRetainLifetimes ? &Result.Lifetimes : nullptr;
        auto* BorrowScopes = bRetainLifetimes ? nullptr : &Result.BorrowScopes;
        auto* ByteLifetimes = &Result.ByteLifetimes;
        if (Count <= ConvertedArguments::InlineCapacity)
        {
            for (std::size_t I = 0; I < Count; ++I)
            {
                Result.Inline[I] = WithLazyContext(
                    [&] { return ToNative(Env, Runtime, Values[I], Types[I], Lifetimes, BorrowScopes, ByteLifetimes); },
                    [&] { return "argument " + (I < Names.size() && !Names[I].empty() ? Names[I] : std::to_string(I)); },
                    false);
            }
        }
        else
        {
            Result.Extra.reserve(Count);
            for (std::size_t I = 0; I < Count; ++I)
            {
                Result.Extra.push_back(WithLazyContext(
                    [&] { return ToNative(Env, Runtime, Values[I], Types[I], Lifetimes, BorrowScopes, ByteLifetimes); },
                    [&] { return "argument " + (I < Names.size() && !Names[I].empty() ? Names[I] : std::to_string(I)); },
                    false));
            }
        }
        Result.CancellationBridges = std::move(Bridges);
        return Result;
    }
}
