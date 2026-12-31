#include <AgentEngine/Interop/NAPI.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <compare>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace AgentEngine::Interop
{
    namespace
    {
        struct JsErrorPending {};

        void Check(napi_status Status, std::string_view Operation)
        {
            if (Status != napi_ok)
                throw std::runtime_error(std::string(Operation) + " failed (napi_status " +
                                         std::to_string(static_cast<int>(Status)) + ")");
        }

        struct IdentityKey
        {
            const void* Pointer;
            std::type_index Type;
            bool ReadOnly;
            auto operator<=>(const IdentityKey&) const = default;
        };

        struct Runtime;
        struct ObjectRecord;

        struct Runtime : std::enable_shared_from_this<Runtime>
        {
            explicit Runtime(Registry Source) : Types(std::move(Source))
            {
                Types.Resolve();
                for (const auto& Export : Types.TypeExports())
                {
                    if (const auto* Native = Types.Find(Export.NativeName))
                        NativeTypes.emplace(Export.NativeType, Native);
                    TypeExports.emplace(Export.NativeType, &Export);
                }
                auto Overridden = [&](std::type_index Type)
                {
                    return Types.FindDescriptor(Type) || Types.FindNative(Type);
                };
                FastScalars = !(Overridden(typeid(bool)) || Overridden(typeid(int)) ||
                                Overridden(typeid(unsigned int)) || Overridden(typeid(long)) ||
                                Overridden(typeid(unsigned long)) || Overridden(typeid(long long)) ||
                                Overridden(typeid(unsigned long long)) || Overridden(typeid(float)) ||
                                Overridden(typeid(double)) || Overridden(typeid(long double)) ||
                                Overridden(typeid(std::string)));
            }
            ~Runtime()
            {
                for (auto& [Key, Reference] : Identity)
                    if (Reference)
                        napi_delete_reference(Env, Reference);
                for (auto& [Name, Reference] : Constructors)
                    if (Reference)
                        napi_delete_reference(Env, Reference);
            }

            Registry Types;
            napi_env Env = nullptr;
            std::map<IdentityKey, napi_ref> Identity;
            std::map<std::string, napi_ref, std::less<>> Constructors;
            std::unordered_map<std::type_index, const TypeInfo*> NativeTypes;
            std::unordered_map<std::type_index, const TypeExport*> TypeExports;
            bool FastScalars = false;
        };

        struct ObjectRecord
        {
            std::shared_ptr<Runtime> Owner;
            NativeObject Native;
            std::shared_ptr<DynamicObject> Owned;
            IdentityKey Key{nullptr, typeid(void), true};
            napi_ref IdentityReference = nullptr;
            bool Disposed = false;
            /** 由 TypeScript 派生类 super() 创建的原生代理实例。 */
            bool ScriptProxy = false;
            /** 与代理共享的 ProxyState；用于回派期间拒绝 dispose 与安全释放。 */
            std::shared_ptr<ProxyState> Proxy{};
        };

        struct ExternalData
        {
            std::shared_ptr<Runtime> Owner;
            const Function* FunctionEntry = nullptr;
            const TypeExport* TypeEntry = nullptr;
            const Method* MethodEntry = nullptr;
            const Property* PropertyEntry = nullptr;
            const StaticValue* StaticEntry = nullptr;
            const TypeInfo* NativeType = nullptr;
            const MethodInfo* NativeMethod = nullptr;
            const PropertyInfo* NativeProperty = nullptr;
        };

        void FinalizeExternal(napi_env, void* Data, void*)
        {
            delete static_cast<ExternalData*>(Data);
        }

        struct ModuleData
        {
            std::shared_ptr<Runtime> Owner;
        };

        void FinalizeModule(napi_env, void* Data, void*)
        {
            delete static_cast<ModuleData*>(Data);
        }

        ExternalData* MakeData(const std::shared_ptr<Runtime>& Runtime,
                               const Function* Function = nullptr, const TypeExport* Type = nullptr,
                               const Method* Method = nullptr, const Property* Property = nullptr,
                               const StaticValue* StaticValue = nullptr)
        {
            return new ExternalData{Runtime, Function, Type, Method, Property, StaticValue};
        }

        struct CallbackArgs
        {
            ExternalData* Data = nullptr;
            napi_value This = nullptr;
            std::array<napi_value, 8> Inline{};
            std::vector<napi_value> Extra;
            std::size_t Count = 0;
            napi_value* Values = nullptr;
        };

        void OwnCallbackData(napi_env Env, napi_value Object, ExternalData* Data)
        {
            Check(napi_wrap(Env, Object, Data, FinalizeExternal, nullptr, nullptr),
                  "napi_wrap callback data");
        }

        ExternalData& GetCallbackData(napi_env Env, napi_callback_info Info)
        {
            void* Data = nullptr;
            Check(napi_get_cb_info(Env, Info, nullptr, nullptr, nullptr, &Data), "napi_get_cb_info data");
            if (!Data)
                throw std::runtime_error("Invalid N-API callback data");
            return *static_cast<ExternalData*>(Data);
        }

        void ReadCallbackArgs(napi_env Env, napi_callback_info Info, CallbackArgs& Args)
        {
            std::size_t Count = Args.Inline.size();
            void* Data = nullptr;
            napi_value This = nullptr;
            Check(napi_get_cb_info(Env, Info, &Count, Args.Inline.data(), &This, &Data),
                  "napi_get_cb_info");
            if (!Data)
                throw std::runtime_error("Invalid N-API callback data");
            Args.Data = static_cast<ExternalData*>(Data);
            Args.This = This;
            if (Count > Args.Inline.size())
            {
                Args.Extra.resize(Count);
                std::size_t Actual = Count;
                Check(napi_get_cb_info(Env, Info, &Actual, Args.Extra.data(), &This, &Data),
                      "napi_get_cb_info arguments");
                Args.Values = Args.Extra.data();
                Args.Count = Actual;
            }
            else
            {
                Args.Values = Args.Inline.data();
                Args.Count = Count;
            }
        }

        napi_value GetThis(napi_env Env, napi_callback_info Info)
        {
            napi_value This = nullptr;
            Check(napi_get_cb_info(Env, Info, nullptr, nullptr, &This, nullptr), "napi_get_cb_info this");
            return This;
        }

        napi_value Undefined(napi_env Env)
        {
            napi_value Result;
            Check(napi_get_undefined(Env, &Result), "napi_get_undefined");
            return Result;
        }

        napi_value Null(napi_env Env)
        {
            napi_value Result;
            Check(napi_get_null(Env, &Result), "napi_get_null");
            return Result;
        }

        napi_value String(napi_env Env, std::string_view Value)
        {
            napi_value Result;
            Check(napi_create_string_utf8(Env, Value.data(), Value.size(), &Result),
                  "napi_create_string_utf8");
            return Result;
        }

        napi_valuetype KindOf(napi_env Env, napi_value Value)
        {
            napi_valuetype Kind;
            Check(napi_typeof(Env, Value, &Kind), "napi_typeof");
            return Kind;
        }

        bool IsUndefined(napi_env Env, napi_value Value) { return KindOf(Env, Value) == napi_undefined; }
        bool IsNull(napi_env Env, napi_value Value) { return KindOf(Env, Value) == napi_null; }

        bool HasOwn(napi_env Env, napi_value Object, std::string_view Name)
        {
            bool Result = false;
            Check(napi_has_named_property(Env, Object, std::string(Name).c_str(), &Result),
                  "napi_has_named_property");
            return Result;
        }

        napi_value GetProperty(napi_env Env, napi_value Object, std::string_view Name)
        {
            napi_value Result;
            Check(napi_get_named_property(Env, Object, std::string(Name).c_str(), &Result),
                  "napi_get_named_property");
            return Result;
        }

        void SetProperty(napi_env Env, napi_value Object, std::string_view Name, napi_value Value)
        {
            Check(napi_set_named_property(Env, Object, std::string(Name).c_str(), Value),
                  "napi_set_named_property");
        }

        void ThrowJsError(napi_env Env, std::string_view Code, std::string_view Message,
                          std::string_view Name = "AgentError", bool bTypeError = false)
        {
            try
            {
                napi_value Error;
                napi_value MessageValue = String(Env, Message);
                Check(bTypeError ? napi_create_type_error(Env, nullptr, MessageValue, &Error)
                                 : napi_create_error(Env, nullptr, MessageValue, &Error),
                      bTypeError ? "napi_create_type_error" : "napi_create_error");
                SetProperty(Env, Error, "code", String(Env, Code));
                SetProperty(Env, Error, "name", String(Env, Name));
                Check(napi_throw(Env, Error), "napi_throw");
            }
            catch (...)
            {
                napi_throw_error(Env, "INTERNAL_ERROR", "Failed to construct JS error");
            }
        }

        [[noreturn]] void TypeError(napi_env, const std::string& Message)
        {
            throw Error("INVALID_VALUE", Message);
        }

        [[noreturn]] void DisposedError(napi_env Env)
        {
            ThrowJsError(Env, "DISPOSED_OBJECT", "Disposed class object", "DisposedError");
            throw JsErrorPending{};
        }

        std::string GetString(napi_env Env, napi_value Value)
        {
            std::size_t Length = 0;
            Check(napi_get_value_string_utf8(Env, Value, nullptr, 0, &Length),
                  "napi_get_value_string_utf8");
            std::string Result(Length + 1, '\0');
            if (Length)
                Check(napi_get_value_string_utf8(Env, Value, Result.data(), Result.size(), &Length),
                      "napi_get_value_string_utf8");
            Result.resize(Length);
            return Result;
        }

        std::vector<std::string> OwnKeys(napi_env Env, napi_value Object)
        {
            napi_value Keys;
            Check(napi_get_all_property_names(Env, Object, napi_key_own_only, napi_key_enumerable,
                                              napi_key_keep_numbers, &Keys),
                  "napi_get_all_property_names");
            std::uint32_t Count = 0;
            Check(napi_get_array_length(Env, Keys, &Count), "napi_get_array_length");
            std::vector<std::string> Result;
            Result.reserve(Count);
            for (std::uint32_t I = 0; I < Count; ++I)
            {
                napi_value Key;
                Check(napi_get_element(Env, Keys, I, &Key), "napi_get_element");
                if (KindOf(Env, Key) != napi_string)
                    throw std::runtime_error("Unknown symbol field in struct value");
                Result.push_back(GetString(Env, Key));
            }
            return Result;
        }

        const TypeInfo* FindType(Runtime& Runtime, std::type_index Type)
        {
            if (const auto It = Runtime.NativeTypes.find(Type); It != Runtime.NativeTypes.end())
                return It->second;
            return Runtime.Types.FindNative(Type);
        }

        bool IsInstanceOf(napi_env Env, napi_value Value, std::string_view GlobalName)
        {
            if (KindOf(Env, Value) != napi_object)
                return false;
            napi_value Global;
            Check(napi_get_global(Env, &Global), "napi_get_global");
            napi_value Constructor = GetProperty(Env, Global, GlobalName);
            if (KindOf(Env, Constructor) != napi_function)
                return false;
            bool Result = false;
            Check(napi_instanceof(Env, Value, Constructor, &Result), "napi_instanceof");
            return Result;
        }

        napi_value ArrayFrom(napi_env Env, napi_value Iterable)
        {
            napi_value Global;
            Check(napi_get_global(Env, &Global), "napi_get_global");
            napi_value Array = GetProperty(Env, Global, "Array");
            napi_value From = GetProperty(Env, Array, "from");
            napi_value Args[1] = {Iterable};
            napi_value Result;
            Check(napi_call_function(Env, Array, From, 1, Args, &Result), "Array.from");
            return Result;
        }

        napi_value NewGlobalInstance(napi_env Env, std::string_view GlobalName)
        {
            napi_value Global;
            Check(napi_get_global(Env, &Global), "napi_get_global");
            napi_value Constructor = GetProperty(Env, Global, GlobalName);
            if (KindOf(Env, Constructor) != napi_function)
                throw std::runtime_error("Missing global constructor '" + std::string(GlobalName) + "'");
            napi_value Args[1] = {Undefined(Env)};
            napi_value Result;
            Check(napi_new_instance(Env, Constructor, 0, Args, &Result), "napi_new_instance");
            return Result;
        }

        const TypeInfo* RequireType(Runtime& Runtime, std::type_index Type)
        {
            const auto* Result = FindType(Runtime, Type);
            if (!Result)
                throw std::runtime_error("Unregistered native type in Interop conversion");
            return Result;
        }

        const TypeExport* FindExport(Runtime& Runtime, const TypeInfo* Native)
        {
            if (const auto It = Runtime.TypeExports.find(Native->NativeType); It != Runtime.TypeExports.end())
                return It->second;
            for (const auto& Entry : Runtime.Types.TypeExports())
                if (Entry.NativeName == Native->Name)
                    return &Entry;
            return nullptr;
        }

        const PropertyInfo* FindProperty(Runtime& Runtime, const TypeInfo* Type, std::string_view Name,
                                         std::set<std::string, std::less<>>& Seen)
        {
            if (!Type || !Seen.insert(Type->Name).second)
                return nullptr;
            for (const auto& Property : Type->Properties)
                if (Property.Name == Name)
                    return &Property;
            for (const auto& Base : Type->Bases)
                if (const auto* BaseType = Runtime.Types.Find(Base.Name))
                    if (const auto* Result = FindProperty(Runtime, BaseType, Name, Seen))
                        return Result;
            return nullptr;
        }

        const PropertyInfo* FindProperty(Runtime& Runtime, const TypeInfo* Type, std::string_view Name)
        {
            std::set<std::string, std::less<>> Seen;
            return FindProperty(Runtime, Type, Name, Seen);
        }

        const MethodInfo* FindMethod(Runtime& Runtime, const TypeInfo* Type, std::string_view Name,
                                     std::string_view Signature, std::set<std::string, std::less<>>& Seen)
        {
            if (!Type || !Seen.insert(Type->Name).second)
                return nullptr;
            for (const auto& Method : Type->Methods)
                if (Method.Name == Name && Method.Type == Signature)
                    return &Method;
            for (const auto& Base : Type->Bases)
                if (const auto* BaseType = Runtime.Types.Find(Base.Name))
                    if (const auto* Result = FindMethod(Runtime, BaseType, Name, Signature, Seen))
                        return Result;
            return nullptr;
        }

        const MethodInfo* FindMethod(Runtime& Runtime, const TypeInfo* Type, std::string_view Name,
                                     std::string_view Signature)
        {
            std::set<std::string, std::less<>> Seen;
            return FindMethod(Runtime, Type, Name, Signature, Seen);
        }

        const char* ReflectionMessage(ReflectionError Error)
        {
            switch (Error)
            {
                case ReflectionError::UnknownType: return "Unknown native type";
                case ReflectionError::UnknownMember: return "Unknown native member";
                case ReflectionError::ReadOnly: return "Object or member is read-only";
                case ReflectionError::ArgumentCount: return "Native argument count mismatch";
                case ReflectionError::TypeMismatch: return "Native argument type mismatch";
                case ReflectionError::AmbiguousOverload: return "Ambiguous native overload";
                case ReflectionError::AmbiguousMember: return "Ambiguous native member";
                case ReflectionError::NotConstructible: return "Type is not constructible";
                case ReflectionError::InvalidObject: return "Invalid native object";
                case ReflectionError::AllocationFailed: return "Native allocation failed";
                case ReflectionError::UnknownEnumName: return "Unknown enum name";
                case ReflectionError::UnknownEnumValue: return "Unknown enum value";
                default: return "Unsupported native reflection operation";
            }
        }

        enum class ClassArguments { Handles };

        napi_value WrapObject(napi_env Env, Runtime& Runtime, const NativeObject& Native);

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
            if (const auto* Descriptor = Runtime.Types.FindDescriptor(Value.type()))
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
                    default:
                        throw std::runtime_error("Unknown value descriptor kind in Interop conversion");
                }
            }
            if (const auto* Object = std::any_cast<NativeObject>(&Value))
                return Object->Pointer ? WrapObject(Env, Runtime, *Object) : Null(Env);
            if (const auto* Info = FindType(Runtime, Value.type()); Info)
            {
                if (Info->Kind == TypeKind::Enum)
                {
                    auto Name = Runtime.Types.Types().EnumToString(Value);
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

        std::any ToNative(napi_env Env, Runtime& Runtime, napi_value Value, std::type_index Type);
        std::any ToNativeWithContext(napi_env Env, Runtime& Runtime, napi_value Value, std::type_index Type,
                                     std::string_view Context);

        std::any ToNativeClass(napi_env Env, napi_value Value, std::type_index Type)
        {
            if (IsNull(Env, Value))
                return NativeObject{nullptr, Type, true};
            if (KindOf(Env, Value) != napi_object)
                throw Error("INVALID_VALUE", "Class object expected");
            ObjectRecord* Record = nullptr;
            napi_status Status = napi_unwrap(Env, Value, reinterpret_cast<void**>(&Record));
            if (Status != napi_ok || !Record)
                throw Error("INVALID_VALUE", "Invalid class object");
            if (Record->Disposed || !Record->Native.Pointer)
                throw Error("DISPOSED_OBJECT", "Disposed class object");
            if (Record->Native.Type != Type)
                throw Error("INVALID_VALUE", "Class object type mismatch");
            NativeObject Result = Record->Native;
            Result.Owned.reset();
            Result.Lifetime = Record->Owned;
            return Result;
        }

        std::any ToNativeRef(napi_env Env, Runtime& Runtime, napi_value Value, const ValueRef& Ref)
        {
            if (Ref.ClassHandle)
                return ToNativeClass(Env, Value, Ref.Type);
            return ToNative(Env, Runtime, Value, Ref.Type);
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

        std::any ToNativeNested(napi_env Env, Runtime& Runtime, napi_value Value, const ValueRef& Ref,
                                std::string_view Path)
        {
            try
            {
                return ToNativeRef(Env, Runtime, Value, Ref);
            }
            catch (const JsErrorPending&)
            {
                throw;
            }
            catch (const Error& ConversionError)
            {
                if (ConversionError.Code != "INVALID_VALUE" && ConversionError.Code != "DISPOSED_OBJECT")
                    throw;
                throw Error(ConversionError.Code, QualifyPath(Path, ConversionError));
            }
            catch (const std::exception& ConversionError)
            {
                throw Error("INVALID_VALUE", QualifyPath(Path, ConversionError));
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

        std::any ToNativeImpl(napi_env Env, Runtime& Runtime, napi_value Value, std::type_index Type)
        {
            if (Type == typeid(void))
                throw std::runtime_error("Cannot convert a JS value to void");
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

            if (const auto* Descriptor = Runtime.Types.FindDescriptor(Type))
            {
                switch (Descriptor->Kind)
                {
                    case ValueKind::Optional:
                        if (IsUndefined(Env, Value))
                            return Descriptor->MakeNone();
                        return Descriptor->MakeSome(ToNativeRef(Env, Runtime, Value, Descriptor->Element));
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
                            Elements.push_back(ToNativeNested(Env, Runtime, Element, Descriptor->Element,
                                                              "[" + std::to_string(Index) + "]"));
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
                            std::any ConvertedKey = ToNativeNested(
                                Env, Runtime, Key, Descriptor->Key,
                                "[" + DescribeJsKey(Env, Key, Index) + "]");
                            std::any ConvertedValue = ToNativeNested(
                                Env, Runtime, MapValue, Descriptor->Value,
                                "[" + DescribeKey(ConvertedKey, Index) + "]");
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
                            Elements.push_back(ToNativeNested(Env, Runtime, Element, Descriptor->Element,
                                                              "[" + std::to_string(Index) + "]"));
                        }
                        return Descriptor->MakeSet(Elements);
                    }
                    default:
                        throw std::runtime_error("Unknown value descriptor kind in Interop conversion");
                }
            }

            // Function/Method descriptions erase pointer/reference spellings to typeid(T).
            // Constructor descriptions retain storage spellings; both arrive here as NativeObject.
            if (const auto* Info = FindType(Runtime, Type); Info && Info->Kind == TypeKind::Class)
                return ToNativeClass(Env, Value, Type);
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
                auto Result = Runtime.Types.Types().EnumFromString(Info->Name, Name);
                if (!Result)
                    throw std::runtime_error("Unknown enum name '" + Name + "'");
                return std::move(*Result);
            }
            if (const auto* Info = FindType(Runtime, Type); Info && Info->Kind == TypeKind::Struct)
            {
                const auto* Export = FindExport(Runtime, Info);
                if (!Export || !Export->Construct)
                    throw std::runtime_error("Struct '" + Info->Name + "' has no value factory");
                if (KindOf(Env, Value) != napi_object || IsNull(Env, Value))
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
                    Fields.push_back(ToNativeWithContext(
                        Env, Runtime, GetProperty(Env, Value, Property.Name), Native->ValueType,
                        "field " + Info->Name + "." + Property.Name));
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
                ObjectRecord* Record = nullptr;
                if (napi_unwrap(Env, Value, reinterpret_cast<void**>(&Record)) == napi_ok && Record &&
                    !Record->Disposed && Record->Native.Pointer)
                {
                    NativeObject Result = Record->Native;
                    Result.Owned.reset();
                    Result.Lifetime = Record->Owned;
                    return Result;
                }
            }
            if (IsNull(Env, Value) && !FindType(Runtime, Type))
                return NativeObject{nullptr, typeid(void), true};
            throw std::runtime_error("Unsupported native parameter type in Interop conversion");
        }

        std::any ToNative(napi_env Env, Runtime& Runtime, napi_value Value, std::type_index Type)
        {
            try
            {
                return ToNativeImpl(Env, Runtime, Value, Type);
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
                                     std::string_view Context)
        {
            try
            {
                return ToNative(Env, Runtime, Value, Type);
            }
            catch (const Error& ConversionError)
            {
                if (ConversionError.Code != "INVALID_VALUE" && ConversionError.Code != "DISPOSED_OBJECT")
                    throw;
                throw Error(ConversionError.Code, std::string(Context) + ": " + ConversionError.what());
            }
        }

        bool TryGetString(napi_env Env, napi_value Value, std::string& Out)
        {
            std::size_t Length = 0;
            if (napi_get_value_string_utf8(Env, Value, nullptr, 0, &Length) != napi_ok)
                return false;
            std::string Text(Length + 1, '\0');
            if (Length && napi_get_value_string_utf8(Env, Value, Text.data(), Text.size(), &Length) != napi_ok)
                return false;
            Text.resize(Length);
            Out = std::move(Text);
            return true;
        }

        std::string ExceptionMessage(napi_env Env, napi_value Exception)
        {
            if (!Exception)
                return {};
            napi_valuetype Kind = napi_undefined;
            if (napi_typeof(Env, Exception, &Kind) != napi_ok)
                return {};
            if (Kind == napi_object || Kind == napi_function)
            {
                napi_value Message = nullptr;
                napi_status Status = napi_get_named_property(Env, Exception, "message", &Message);
                if (Status == napi_pending_exception)
                {
                    napi_value Ignored = nullptr;
                    napi_get_and_clear_last_exception(Env, &Ignored);
                }
                else if (Status == napi_ok && Message)
                {
                    napi_valuetype MessageKind = napi_undefined;
                    if (napi_typeof(Env, Message, &MessageKind) == napi_ok && MessageKind == napi_string)
                    {
                        std::string Text;
                        if (TryGetString(Env, Message, Text) && !Text.empty())
                            return Text;
                    }
                }
            }
            napi_value Coerced = nullptr;
            napi_status Status = napi_coerce_to_string(Env, Exception, &Coerced);
            if (Status == napi_pending_exception)
            {
                napi_value Ignored = nullptr;
                napi_get_and_clear_last_exception(Env, &Ignored);
                return {};
            }
            if (Status == napi_ok && Coerced)
            {
                napi_valuetype CoercedKind = napi_undefined;
                if (napi_typeof(Env, Coerced, &CoercedKind) == napi_ok && CoercedKind == napi_string)
                {
                    std::string Text;
                    if (TryGetString(Env, Coerced, Text))
                        return Text;
                }
            }
            return {};
        }

        void ClearPendingException(napi_env Env)
        {
            bool bPending = false;
            if (napi_is_exception_pending(Env, &bPending) == napi_ok && bPending)
            {
                napi_value Ignored = nullptr;
                napi_get_and_clear_last_exception(Env, &Ignored);
            }
        }

        [[noreturn]] void ThrowPendingException(napi_env Env, std::string_view Context)
        {
            napi_value Exception = nullptr;
            napi_status Status = napi_get_and_clear_last_exception(Env, &Exception);
            std::string Message = Status == napi_ok ? ExceptionMessage(Env, Exception) : std::string{};
            if (Message.empty())
                Message = std::string(Context) + ": JavaScript exception";
            throw Error("INTERNAL_ERROR", std::move(Message));
        }

        napi_value GetNamedPropertySafe(napi_env Env, napi_value Object, std::string_view Name,
                                        std::string_view Context)
        {
            std::string Key(Name);
            napi_value Result = nullptr;
            napi_status Status = napi_get_named_property(Env, Object, Key.c_str(), &Result);
            if (Status == napi_pending_exception)
                ThrowPendingException(Env, Context);
            if (Status != napi_ok || !Result)
                throw Error("COMMAND_FAILED",
                            std::string(Context) + ": failed to read property '" + Key + "'");
            return Result;
        }

        const Method* FindExportMethod(const TypeExport& Export, std::string_view Name)
        {
            for (const auto& Entry : Export.Methods)
                if (Entry.Name == Name)
                    return &Entry;
            return nullptr;
        }

        struct ProxyContext
        {
            napi_env Env = nullptr;
            napi_ref WeakObject = nullptr;
            std::shared_ptr<Runtime> Owner;
            const TypeExport* Export = nullptr;
            std::thread::id Thread{};
        };

        void CheckProxyThread(const ProxyContext& Context)
        {
            if (std::this_thread::get_id() != Context.Thread)
                throw Error("INTERNAL_ERROR",
                            "TypeScript override invocation from another thread is not supported");
        }

        napi_value ProxyObject(napi_env Env, napi_ref WeakObject)
        {
            napi_value Object = nullptr;
            napi_status Status = napi_get_reference_value(Env, WeakObject, &Object);
            if (Status != napi_ok || !Object)
                throw Error("DISPOSED_OBJECT", "Disposed class object");
            napi_valuetype Kind = napi_undefined;
            if (napi_typeof(Env, Object, &Kind) != napi_ok || Kind == napi_undefined ||
                Kind == napi_null)
                throw Error("DISPOSED_OBJECT", "Disposed class object");
            return Object;
        }

        napi_value BasePrototype(napi_env Env, Runtime& Owner, const TypeExport& Export)
        {
            auto Constructor = Owner.Constructors.find(Export.NativeName);
            if (Constructor == Owner.Constructors.end())
                throw Error("INTERNAL_ERROR",
                            "Missing registered class constructor for '" + Export.NativeName + "'");
            napi_value Function = nullptr;
            napi_status Status = napi_get_reference_value(Env, Constructor->second, &Function);
            if (Status != napi_ok || !Function)
                throw Error("INTERNAL_ERROR",
                            "Missing registered class constructor for '" + Export.NativeName + "'");
            napi_valuetype Kind = napi_undefined;
            if (napi_typeof(Env, Function, &Kind) != napi_ok || Kind == napi_undefined ||
                Kind == napi_null)
                throw Error("INTERNAL_ERROR",
                            "Missing registered class constructor for '" + Export.NativeName + "'");
            return GetNamedPropertySafe(Env, Function, "prototype", "class '" + Export.NativeName + "'");
        }

        bool ProxyHasOverride(void* RawContext, std::string_view Name)
        {
            auto& Context = *static_cast<ProxyContext*>(RawContext);
            CheckProxyThread(Context);
            napi_env Env = Context.Env;
            napi_ref WeakObject = Context.WeakObject;
            std::shared_ptr<Runtime> Owner = Context.Owner;
            const TypeExport* Export = Context.Export;
            napi_value Object = ProxyObject(Env, WeakObject);
            const std::string Key(Name);
            napi_value Current = GetNamedPropertySafe(Env, Object, Name, "reading override '" + Key + "'");
            napi_valuetype Kind = napi_undefined;
            if (napi_typeof(Env, Current, &Kind) != napi_ok)
                throw Error("COMMAND_FAILED", "Failed to inspect TypeScript override '" + Key + "'");
            if (Kind != napi_function)
                return false;
            napi_value Prototype = BasePrototype(Env, *Owner, *Export);
            napi_value Base =
                GetNamedPropertySafe(Env, Prototype, Name, "reading base method '" + Key + "'");
            bool bSame = false;
            napi_status Status = napi_strict_equals(Env, Current, Base, &bSame);
            if (Status != napi_ok)
                throw Error("COMMAND_FAILED", "Failed to compare TypeScript override '" + Key + "'");
            return !bSame;
        }

        std::any ProxyInvoke(void* RawContext, std::string_view Name, std::span<const std::any> Args,
                             bool* bInvoked)
        {
            auto& Context = *static_cast<ProxyContext*>(RawContext);
            CheckProxyThread(Context);
            napi_env Env = Context.Env;
            napi_ref WeakObject = Context.WeakObject;
            std::shared_ptr<Runtime> Owner = Context.Owner;
            const TypeExport* Export = Context.Export;
            if (bInvoked)
                *bInvoked = false;
            napi_value Object = ProxyObject(Env, WeakObject);
            const std::string Key(Name);
            napi_value Function =
                GetNamedPropertySafe(Env, Object, Name, "reading override '" + Key + "'");
            napi_valuetype Kind = napi_undefined;
            if (napi_typeof(Env, Function, &Kind) != napi_ok)
                throw Error("COMMAND_FAILED", "Failed to inspect TypeScript override '" + Key + "'");
            if (Kind != napi_function)
                return {};
            napi_value Prototype = BasePrototype(Env, *Owner, *Export);
            napi_value Base =
                GetNamedPropertySafe(Env, Prototype, Name, "reading base method '" + Key + "'");
            bool bSame = false;
            napi_status CompareStatus = napi_strict_equals(Env, Function, Base, &bSame);
            if (CompareStatus != napi_ok)
                throw Error("COMMAND_FAILED", "Failed to compare TypeScript override '" + Key + "'");
            if (bSame)
                return {};
            if (bInvoked)
                *bInvoked = true;
            const Method* Entry = FindExportMethod(*Export, Name);
            if (!Entry)
                throw Error("INTERNAL_ERROR", "Unknown TypeScript override method '" + Key + "'");
            std::vector<napi_value> Values;
            Values.reserve(Args.size());
            try
            {
                for (const auto& Arg : Args)
                    Values.push_back(ToJS(Env, *Owner, Arg));
            }
            catch (...)
            {
                ClearPendingException(Env);
                throw;
            }
            napi_value Result = nullptr;
            napi_status Status =
                napi_call_function(Env, Object, Function, Values.size(), Values.data(), &Result);
            if (Status == napi_pending_exception)
                ThrowPendingException(Env, "invoking TypeScript override '" + Key + "'");
            if (Status != napi_ok)
                throw Error("COMMAND_FAILED",
                            "Failed to invoke TypeScript override '" + Key + "' (napi_status " +
                                std::to_string(static_cast<int>(Status)) + ")");
            if (Entry->ReturnType == typeid(void))
                return {};
            try
            {
                return ToNativeWithContext(Env, *Owner, Result, Entry->ReturnType,
                                           "result of TypeScript override '" + Key + "'");
            }
            catch (...)
            {
                ClearPendingException(Env);
                throw;
            }
        }

        void DestroyProxyContext(void* RawContext)
        {
            auto* Context = static_cast<ProxyContext*>(RawContext);
            if (!Context)
                return;
            if (Context->WeakObject)
            {
                napi_delete_reference(Context->Env, Context->WeakObject);
                Context->WeakObject = nullptr;
            }
            delete Context;
        }

        std::shared_ptr<ProxyState> MakeProxyState(napi_env Env, const std::shared_ptr<Runtime>& Owner,
                                                   const TypeExport* Export, napi_value Object)
        {
            napi_ref Weak = nullptr;
            Check(napi_create_reference(Env, Object, 0, &Weak), "napi_create_reference proxy");
            auto* Context = new ProxyContext{Env, Weak, Owner, Export, std::this_thread::get_id()};
            ProxyCallbacks Callbacks{&ProxyInvoke, &ProxyHasOverride, &DestroyProxyContext};
            try
            {
                return std::make_shared<ProxyState>(Context, Callbacks);
            }
            catch (...)
            {
                DestroyProxyContext(Context);
                throw;
            }
        }

        void FinalizeObject(napi_env, void* Data, void*)
        {
            auto* Record = static_cast<ObjectRecord*>(Data);
            if (Record->IdentityReference)
            {
                auto It = Record->Owner->Identity.find(Record->Key);
                if (It != Record->Owner->Identity.end() && It->second == Record->IdentityReference)
                {
                    napi_delete_reference(Record->Owner->Env, Record->IdentityReference);
                    Record->Owner->Identity.erase(It);
                }
            }
            // 先释放代理持有对象，再释放共享的 ProxyState，确保弱引用/上下文在最后销毁。
            Record->Owned.reset();
            Record->Proxy.reset();
            delete Record;
        }

        napi_value WrapObject(napi_env Env, Runtime& Runtime, const NativeObject& Native)
        {
            const auto* Info = RequireType(Runtime, Native.Type);
            if (Info->Kind != TypeKind::Class)
                throw std::runtime_error("NativeObject does not refer to a class");
            const IdentityKey Key{Native.Pointer, Native.Type, Native.ReadOnly};
            if (auto It = Runtime.Identity.find(Key); It != Runtime.Identity.end())
            {
                napi_value Existing = nullptr;
                Check(napi_get_reference_value(Env, It->second, &Existing), "napi_get_reference_value");
                ObjectRecord* ExistingRecord = nullptr;
                bool bUsable = false;
                if (!IsNull(Env, Existing) && !IsUndefined(Env, Existing) &&
                    KindOf(Env, Existing) == napi_object &&
                    napi_unwrap(Env, Existing, reinterpret_cast<void**>(&ExistingRecord)) == napi_ok &&
                    ExistingRecord && !ExistingRecord->Disposed)
                    bUsable = true;
                if (bUsable)
                {
                    if (Native.Owned)
                    {
                        if (ExistingRecord->Owned)
                        {
                            if (ExistingRecord->Owned != Native.Owned)
                                throw std::runtime_error(
                                    "Conflicting native ownership for existing object wrapper");
                        }
                        else
                            ExistingRecord->Owned = Native.Owned;
                    }
                    return Existing;
                }
                if (ExistingRecord)
                    ExistingRecord->IdentityReference = nullptr;
                napi_delete_reference(Env, It->second);
                Runtime.Identity.erase(It);
            }

            NativeObject Stored = Native;
            Stored.Owned.reset();
            Stored.Lifetime.reset();
            auto Owned = Native.Owned;
            napi_value Object;
            Check(napi_create_object(Env, &Object), "napi_create_object");
            auto* Record = new ObjectRecord{Runtime.shared_from_this(), Stored, std::move(Owned), Key};
            Check(napi_wrap(Env, Object, Record, FinalizeObject, nullptr, nullptr), "napi_wrap");
            Check(napi_create_reference(Env, Object, 0, &Record->IdentityReference),
                  "napi_create_reference");
            Runtime.Identity.emplace(Key, Record->IdentityReference);

            auto Constructor = Runtime.Constructors.find(Info->Name);
            napi_value Prototype = Undefined(Env);
            if (Constructor != Runtime.Constructors.end())
            {
                napi_value Function = nullptr;
                Check(napi_get_reference_value(Env, Constructor->second, &Function),
                      "napi_get_reference_value constructor");
                if (!IsNull(Env, Function) && !IsUndefined(Env, Function))
                    Prototype = GetProperty(Env, Function, "prototype");
            }
            if (!IsUndefined(Env, Prototype))
                SetProperty(Env, Object, "__proto__", Prototype);
            return Object;
        }

        ObjectRecord& GetObject(napi_env Env, napi_value Object)
        {
            ObjectRecord* Record = nullptr;
            Check(napi_unwrap(Env, Object, reinterpret_cast<void**>(&Record)), "napi_unwrap");
            if (!Record)
                throw std::runtime_error("Invalid class wrapper");
            if (Record->Disposed || !Record->Native.Pointer)
                DisposedError(Env);
            return *Record;
        }

        struct ConvertedArguments
        {
            static constexpr std::size_t InlineCapacity = 8;
            std::array<std::any, InlineCapacity> Inline;
            std::vector<std::any> Extra;
            std::size_t Count = 0;

            std::span<const std::any> View() const
            {
                return Count <= InlineCapacity
                    ? std::span<const std::any>(Inline.data(), Count)
                    : std::span<const std::any>(Extra.data(), Extra.size());
            }
        };

        ConvertedArguments ConvertArguments(napi_env Env, Runtime& Runtime,
                                            std::span<const std::type_index> Types,
                                            std::size_t Count, napi_value* Values,
                                            std::span<const std::string> Names = {})
        {
            ConvertedArguments Result;
            Result.Count = Count;
            if (Count <= ConvertedArguments::InlineCapacity)
            {
                for (std::size_t I = 0; I < Count; ++I)
                {
                    const auto Name = I < Names.size() && !Names[I].empty() ? Names[I] : std::to_string(I);
                    Result.Inline[I] = ToNativeWithContext(Env, Runtime, Values[I], Types[I],
                                                           "argument " + Name);
                }
            }
            else
            {
                Result.Extra.reserve(Count);
                for (std::size_t I = 0; I < Count; ++I)
                {
                    const auto Name = I < Names.size() && !Names[I].empty() ? Names[I] : std::to_string(I);
                    Result.Extra.push_back(ToNativeWithContext(Env, Runtime, Values[I], Types[I],
                                                               "argument " + Name));
                }
            }
            return Result;
        }

        napi_value CallbackResult(napi_env Env, napi_callback_info Info, auto&& Body)
        {
            try
            {
                return Body();
            }
            catch (const JsErrorPending&)
            {
                return nullptr;
            }
            catch (const Error& StructuredError)
            {
                ThrowJsError(Env, StructuredError.Code, StructuredError.what());
                return nullptr;
            }
            catch (const std::exception& Exception)
            {
                ThrowJsError(Env, "INTERNAL_ERROR", Exception.what());
                return nullptr;
            }
            catch (...)
            {
                ThrowJsError(Env, "INTERNAL_ERROR", "Unknown C++ exception in Interop call");
                return nullptr;
            }
        }

        napi_value FunctionCallback(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                CallbackArgs CallArgs;
                ReadCallbackArgs(Env, Info, CallArgs);
                ExternalData& Data = *CallArgs.Data;
                auto Runtime = Data.Owner;
                if (!Data.FunctionEntry)
                    throw std::runtime_error("Missing function description");
                std::size_t Count = CallArgs.Count;
                napi_value* Values = CallArgs.Values;
                const auto& Function = *Data.FunctionEntry;
                const std::size_t Required = Function.RequiredArguments == Function::FullArguments ?
                                                                           Function.Parameters.size() :
                                                                           Function.RequiredArguments;
                while (Count > Required && IsUndefined(Env, Values[Count - 1]))
                    --Count;
                if (Count < Required || Count > Function.Parameters.size())
                    throw std::runtime_error("Argument count mismatch for function '" + Function.Name + "'");
                auto Args = ConvertArguments(Env, *Runtime, Function.Parameters, Count, Values,
                                             Function.ParameterNames);
                return ToJS(Env, *Runtime, Function.Invoke(Args.View()));
            });
        }

        bool IsIntegralType(std::type_index Type)
        {
#define AGENT_INTEGRAL_TYPE(T) if (Type == typeid(T)) return true;
            AGENT_INTEGRAL_TYPE(char)
            AGENT_INTEGRAL_TYPE(signed char)
            AGENT_INTEGRAL_TYPE(unsigned char)
            AGENT_INTEGRAL_TYPE(wchar_t)
            AGENT_INTEGRAL_TYPE(char16_t)
            AGENT_INTEGRAL_TYPE(char32_t)
            AGENT_INTEGRAL_TYPE(char8_t)
            AGENT_INTEGRAL_TYPE(short)
            AGENT_INTEGRAL_TYPE(unsigned short)
            AGENT_INTEGRAL_TYPE(int)
            AGENT_INTEGRAL_TYPE(unsigned int)
            AGENT_INTEGRAL_TYPE(long)
            AGENT_INTEGRAL_TYPE(unsigned long)
            AGENT_INTEGRAL_TYPE(long long)
            AGENT_INTEGRAL_TYPE(unsigned long long)
#undef AGENT_INTEGRAL_TYPE
            return false;
        }

        std::size_t ConversionScore(napi_env Env, napi_value Value, std::type_index Type)
        {
            if (KindOf(Env, Value) == napi_number && !IsIntegralType(Type))
                return 1; // 整数 number 优先匹配 integral，而不是 floating。
            return 0;
        }

        napi_value ConstructCallback(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                napi_value Target = nullptr;
                Check(napi_get_new_target(Env, Info, &Target), "napi_get_new_target");
                if (IsUndefined(Env, Target))
                    throw std::runtime_error("Class constructors must be called with new");
                CallbackArgs CallArgs;
                ReadCallbackArgs(Env, Info, CallArgs);
                ExternalData& Data = *CallArgs.Data;
                auto Runtime = Data.Owner;
                if (!Data.TypeEntry)
                    throw std::runtime_error("Missing constructor type description");
                const auto& Export = *Data.TypeEntry;
                const auto* Native = Data.NativeType ? Data.NativeType : RequireType(*Runtime, Export.NativeType);
                const auto Constructor = Runtime->Constructors.find(Native->Name);
                if (Constructor == Runtime->Constructors.end())
                    throw std::runtime_error("Missing registered class constructor");
                napi_value Expected = nullptr;
                Check(napi_get_reference_value(Env, Constructor->second, &Expected),
                      "napi_get_reference_value new target");
                bool bSame = false;
                Check(napi_strict_equals(Env, Target, Expected, &bSame), "napi_strict_equals new target");
                const bool bScriptProxy = !bSame;
                if (bScriptProxy && !Export.Subclassable)
                    throw Error("INVALID_VALUE",
                                "Type '" + Export.Name + "' is not subclassable from TypeScript");
                std::size_t Count = CallArgs.Count;
                napi_value* Values = CallArgs.Values;
                const std::size_t OriginalCount = Count;
                const auto IsConstructorPublic = [&](const AgentEngine::ConstructorInfo& Constructor)
                {
                    if (Export.ConstructorPublic.empty())
                        return true;
                    const auto It = std::ranges::find(Export.ConstructorSignatures, Constructor.Signature);
                    return It != Export.ConstructorSignatures.end() &&
                           Export.ConstructorPublic[static_cast<std::size_t>(
                               It - Export.ConstructorSignatures.begin())];
                };
                std::size_t MinimumRequired = std::numeric_limits<std::size_t>::max();
                for (const auto& Constructor : Native->Constructors)
                {
                    if (!bScriptProxy && !IsConstructorPublic(Constructor))
                        continue;
                    if (OriginalCount >= Constructor.RequiredArguments &&
                        OriginalCount <= Constructor.ParameterTypes.size())
                        MinimumRequired = std::min(MinimumRequired, Constructor.RequiredArguments);
                }
                if (MinimumRequired != std::numeric_limits<std::size_t>::max())
                    while (Count > MinimumRequired && IsUndefined(Env, Values[Count - 1]))
                        --Count;

                struct Candidate
                {
                    const AgentEngine::ConstructorInfo* Info;
                    ConvertedArguments Args;
                    std::size_t Score;
                };
                std::vector<Candidate> Candidates;
                std::string LastError;
                for (const auto& Constructor : Native->Constructors)
                {
                    if (!bScriptProxy && !IsConstructorPublic(Constructor))
                        continue;
                    if (Count < Constructor.RequiredArguments || Count > Constructor.ParameterTypes.size())
                        continue;
                    try
                    {
                        std::span<const std::string> Names;
                        if (Export.ConstructorParameterNames.size() == Export.ConstructorSignatures.size())
                        {
                            const auto It = std::ranges::find(Export.ConstructorSignatures, Constructor.Signature);
                            if (It != Export.ConstructorSignatures.end())
                                Names = Export.ConstructorParameterNames[static_cast<std::size_t>(
                                    It - Export.ConstructorSignatures.begin())];
                        }
                        auto Args = ConvertArguments(Env, *Runtime, Constructor.ParameterTypes, Count,
                                                     Values, Names);
                        std::size_t Score = 0;
                        for (std::size_t I = 0; I < Count; ++I)
                            Score += ConversionScore(Env, Values[I], Constructor.ParameterTypes[I]);
                        Candidates.push_back({&Constructor, std::move(Args), Score});
                    }
                    catch (const JsErrorPending&)
                    {
                        throw;
                    }
                    catch (const Error& ConversionError)
                    {
                        if (ConversionError.Code != "INVALID_VALUE")
                            throw;
                        LastError = ConversionError.what();
                    }
                }
                if (Candidates.empty())
                    throw Error("INVALID_VALUE", LastError.empty() ? "No matching native constructor" : LastError);
                const auto BestScore = std::ranges::min_element(Candidates, {}, &Candidate::Score)->Score;
                std::vector<const Candidate*> Best;
                for (const auto& Candidate : Candidates)
                    if (Candidate.Score == BestScore)
                        Best.push_back(&Candidate);
                if (Best.size() != 1)
                    throw Error("AMBIGUOUS_OVERLOAD", "Ambiguous native constructor for '" + Export.Name + "'");
                const auto& Selected = *Best.front();
                bool bListed = true;
                const bool bPublic = IsConstructorPublic(*Selected.Info);
                if (!Export.ConstructorPublic.empty())
                {
                    const auto It =
                        std::ranges::find(Export.ConstructorSignatures, Selected.Info->Signature);
                    bListed = It != Export.ConstructorSignatures.end();
                }
                if (bScriptProxy)
                {
                    if (!bListed)
                        throw Error("INVALID_VALUE",
                                    "Constructor of '" + Export.Name + "' is not exposed to TypeScript");
                    if (!Export.CreateProxy)
                        throw std::runtime_error("Subclassable class '" + Export.Name +
                                                 "' has no proxy factory");
                    napi_value This = CallArgs.This;
                    auto State = MakeProxyState(Env, Runtime, &Export, This);
                    for (const auto& Method : Export.Methods)
                    {
                        if (!Method.PureVirtual)
                            continue;
                        if (!State->HasOverride(Method.Name))
                            throw Error("INVALID_VALUE",
                                        "TypeScript subclass of '" + Export.Name +
                                            "' does not implement pure virtual method '" + Method.Name + "'");
                    }
                    CreationResult Created = Export.CreateProxy(Runtime->Types, Selected.Args.View(),
                                                                Selected.Info->Signature, State);
                    if (!Created)
                        throw Error("CONSTRUCTION_FAILED", ReflectionMessage(Created.error()));
                    auto Owned = std::make_shared<DynamicObject>(std::move(*Created));
                    NativeObject Handle = Export.Handle(*Owned);
                    if (!Handle.Pointer || Handle.Type != Native->NativeType)
                        throw std::runtime_error("Proxy factory returned an invalid native object handle");
                    NativeObject Stored = Handle;
                    Stored.Owned.reset();
                    auto* Record = new ObjectRecord{Runtime->shared_from_this(), Stored, std::move(Owned),
                                                   {Stored.Pointer, Stored.Type, Stored.ReadOnly}};
                    Record->ScriptProxy = true;
                    Record->Proxy = State;
                    Check(napi_wrap(Env, This, Record, FinalizeObject, nullptr, nullptr),
                          "napi_wrap constructed proxy");
                    Check(napi_create_reference(Env, This, 0, &Record->IdentityReference),
                          "napi_create_reference constructed proxy");
                    Runtime->Identity.emplace(Record->Key, Record->IdentityReference);
                    return This;
                }
                if (!bPublic)
                    throw Error("INVALID_VALUE",
                                "Constructor of '" + Export.Name +
                                    "' is protected or not accessible from TypeScript");
                CreationResult Created = std::unexpected(ReflectionError::NotConstructible);
                if (Export.CreateObject)
                    Created = Export.CreateObject(Runtime->Types, Selected.Args.View(), Selected.Info->Signature);
                else
                    Created = Runtime->Types.Types().Create(Native->Name, Selected.Args.View(),
                                                           Selected.Info->Signature);
                if (!Created)
                    throw Error("CONSTRUCTION_FAILED", ReflectionMessage(Created.error()));
                auto Owned = std::make_shared<DynamicObject>(std::move(*Created));
                NativeObject Handle = Export.Handle(*Owned);
                if (!Handle.Pointer || Handle.Type != Native->NativeType)
                    throw std::runtime_error("Constructor returned an invalid native object handle");
                NativeObject Stored = Handle;
                Stored.Owned.reset();
                napi_value This = GetThis(Env, Info);
                auto* Record = new ObjectRecord{Runtime->shared_from_this(), Stored, std::move(Owned),
                                               {Stored.Pointer, Stored.Type, Stored.ReadOnly}};
                Check(napi_wrap(Env, This, Record, FinalizeObject, nullptr, nullptr), "napi_wrap constructed");
                Check(napi_create_reference(Env, This, 0, &Record->IdentityReference),
                      "napi_create_reference constructed");
                Runtime->Identity.emplace(Record->Key, Record->IdentityReference);
                return This;
            });
        }

        napi_value DisposeCallback(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                std::size_t Count = 0;
                Check(napi_get_cb_info(Env, Info, &Count, nullptr, nullptr, nullptr), "napi_get_cb_info");
                if (Count)
                    throw std::runtime_error("dispose() takes no arguments");
                napi_value This = GetThis(Env, Info);
                ObjectRecord* Record = nullptr;
                Check(napi_unwrap(Env, This, reinterpret_cast<void**>(&Record)), "napi_unwrap");
                if (!Record)
                    throw std::runtime_error("Invalid class wrapper");
                if (Record->Disposed)
                    return Undefined(Env);
                if (Record->ScriptProxy && Record->Proxy && Record->Proxy->ActiveDepth() > 0)
                    throw Error("INVALID_VALUE",
                                "Cannot dispose a TypeScript subclass object during an override call");
                if (Record->IdentityReference)
                {
                    auto It = Record->Owner->Identity.find(Record->Key);
                    if (It != Record->Owner->Identity.end() &&
                        It->second == Record->IdentityReference)
                    {
                        napi_delete_reference(Env, Record->IdentityReference);
                        Record->Owner->Identity.erase(It);
                    }
                    Record->IdentityReference = nullptr;
                }
                Record->Owned.reset();
                Record->Proxy.reset();
                Record->Native.Pointer = nullptr;
                Record->Disposed = true;
                return Undefined(Env);
            });
        }

        napi_value MethodCallback(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                CallbackArgs CallArgs;
                ReadCallbackArgs(Env, Info, CallArgs);
                ExternalData& Data = *CallArgs.Data;
                auto Runtime = Data.Owner;
                if (!Data.TypeEntry || !Data.MethodEntry)
                    throw std::runtime_error("Missing method description");
                napi_value This = CallArgs.This;
                const auto* NativeMethod = Data.NativeMethod;
                if (!NativeMethod)
                    throw std::runtime_error("Missing native method description");
                ObjectRecord* Instance = NativeMethod->bStatic ? nullptr : &GetObject(Env, This);
                if (Instance && Instance->Native.Type != Data.TypeEntry->NativeType)
                    throw Error("INVALID_VALUE", "Class object type mismatch");
                if (Instance && Instance->ScriptProxy && Data.MethodEntry->PureVirtual)
                    throw Error("INVALID_VALUE", "Pure virtual method cannot be called directly");
                NativeObject Receiver{};
                if (Instance)
                {
                    Receiver = Instance->Native;
                    Receiver.Owned.reset();
                    Receiver.Lifetime = Instance->Owned;
                }
                std::size_t Count = CallArgs.Count;
                napi_value* Values = CallArgs.Values;
                while (Count > NativeMethod->RequiredArguments && IsUndefined(Env, Values[Count - 1]))
                    --Count;
                if (Count < NativeMethod->RequiredArguments || Count > NativeMethod->ParameterTypes.size())
                    throw std::runtime_error("Argument count mismatch for method '" + Data.MethodEntry->Name + "'");
                auto Args = ConvertArguments(Env, *Runtime, NativeMethod->ParameterTypes, Count, Values,
                                             Data.MethodEntry->ParameterNames);
                if (NativeMethod->bStatic)
                    return ToJS(Env, *Runtime, Data.MethodEntry->InvokeObject(Runtime->Types, NativeObject{}, Args.View()));
                if (Instance->Disposed || !Instance->Native.Pointer)
                    DisposedError(Env);
                if (Instance->Native.Type != Data.TypeEntry->NativeType)
                    throw Error("INVALID_VALUE", "Class object type mismatch");
                if (Instance->ScriptProxy && Data.MethodEntry->InvokeBaseObject)
                    return ToJS(Env, *Runtime,
                                Data.MethodEntry->InvokeBaseObject(Runtime->Types, Receiver, Args.View()));
                return ToJS(Env, *Runtime, Data.MethodEntry->InvokeObject(Runtime->Types, Receiver, Args.View()));
            });
        }

        napi_value PropertyGetter(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                CallbackArgs CallArgs;
                ReadCallbackArgs(Env, Info, CallArgs);
                ExternalData& Data = *CallArgs.Data;
                auto Runtime = Data.Owner;
                if (!Data.TypeEntry || !Data.PropertyEntry)
                    throw std::runtime_error("Missing property description");
                const auto* NativeProperty = Data.NativeProperty;
                if (!NativeProperty)
                    throw std::runtime_error("Missing native property description");
                if (NativeProperty->bStatic)
                    return ToJS(Env, *Runtime, Data.PropertyEntry->ReadObject(Runtime->Types, NativeObject{}));
                auto& Record = GetObject(Env, CallArgs.This);
                if (Record.Native.Type != Data.TypeEntry->NativeType)
                    throw Error("INVALID_VALUE", "Class object type mismatch");
                return ToJS(Env, *Runtime, Data.PropertyEntry->ReadObject(Runtime->Types, Record.Native));
            });
        }

        napi_value PropertySetter(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                CallbackArgs CallArgs;
                ReadCallbackArgs(Env, Info, CallArgs);
                ExternalData& Data = *CallArgs.Data;
                auto Runtime = Data.Owner;
                if (!Data.TypeEntry || !Data.PropertyEntry)
                    throw std::runtime_error("Missing property description");
                const auto* NativeProperty = Data.NativeProperty;
                if (!NativeProperty)
                    throw std::runtime_error("Missing native property description");
                if (Data.PropertyEntry->ReadOnly)
                    throw std::runtime_error("Property '" + Data.PropertyEntry->Name + "' is read-only");
                ObjectRecord* Instance = NativeProperty->bStatic ? nullptr : &GetObject(Env, CallArgs.This);
                if (Instance && Instance->Native.Type != Data.TypeEntry->NativeType)
                    throw Error("INVALID_VALUE", "Class object type mismatch");
                if (Instance && Instance->Native.ReadOnly)
                    throw std::runtime_error("Property '" + Data.PropertyEntry->Name + "' is read-only");
                NativeObject Receiver{};
                if (Instance)
                {
                    Receiver = Instance->Native;
                    Receiver.Owned.reset();
                    Receiver.Lifetime = Instance->Owned;
                }
                if (CallArgs.Count != 1)
                    throw std::runtime_error("Property setter requires one value");
                auto Converted = ToNativeWithContext(Env, *Runtime, CallArgs.Values[0], NativeProperty->ValueType,
                                                     "property " + Data.PropertyEntry->Name);
                if (NativeProperty->bStatic)
                    Data.PropertyEntry->WriteObject(Runtime->Types, NativeObject{}, Converted);
                else
                {
                    if (Instance->Disposed || !Instance->Native.Pointer)
                        DisposedError(Env);
                    if (Instance->Native.Type != Data.TypeEntry->NativeType)
                        throw Error("INVALID_VALUE", "Class object type mismatch");
                    if (Instance->Native.ReadOnly)
                        throw std::runtime_error("Property '" + Data.PropertyEntry->Name + "' is read-only");
                    Data.PropertyEntry->WriteObject(Runtime->Types, Receiver, Converted);
                }
                return Undefined(Env);
            });
        }

        napi_value StaticGetter(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                auto& Data = GetCallbackData(Env, Info);
                if (!Data.StaticEntry)
                    throw std::runtime_error("Missing static value description");
                return ToJS(Env, *Data.Owner, Data.StaticEntry->Get(Data.Owner->Types));
            });
        }

        napi_value StaticSetter(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                auto& Data = GetCallbackData(Env, Info);
                if (!Data.StaticEntry)
                    throw std::runtime_error("Missing static value description");
                if (Data.StaticEntry->ReadOnly)
                    throw std::runtime_error("Static value '" + Data.StaticEntry->Name + "' is read-only");
                std::size_t Count = 0;
                Check(napi_get_cb_info(Env, Info, &Count, nullptr, nullptr, nullptr), "napi_get_cb_info");
                if (Count != 1)
                    throw std::runtime_error("Static setter requires one value");
                std::vector<napi_value> Values(Count);
                Check(napi_get_cb_info(Env, Info, &Count, Values.data(), nullptr, nullptr),
                      "napi_get_cb_info arguments");
                auto Converted = ToNativeWithContext(Env, *Data.Owner, Values[0], Data.StaticEntry->Type,
                                                     "static value " + Data.StaticEntry->Name);
                Data.StaticEntry->Set(Data.Owner->Types, Converted);
                return Undefined(Env);
            });
        }

        void DefineMethod(napi_env Env, napi_value Object, const std::string& Name,
                          const std::shared_ptr<Runtime>& Runtime, const TypeExport* Type, const Method* Method,
                          const TypeInfo* NativeType, const MethodInfo* NativeMethod)
        {
            ExternalData* Data = MakeData(Runtime, nullptr, Type, Method);
            Data->NativeType = NativeType;
            Data->NativeMethod = NativeMethod;
            napi_value Callback;
            Check(napi_create_function(Env, Name.c_str(), Name.size(), MethodCallback, Data, &Callback),
                  "napi_create_function method");
            OwnCallbackData(Env, Callback, Data);
            napi_property_descriptor Descriptor{Name.c_str(), nullptr, nullptr, nullptr, nullptr,
                                                Callback, napi_enumerable, nullptr};
            Check(napi_define_properties(Env, Object, 1, &Descriptor), "napi_define_properties method");
        }

        void DefineAccessor(napi_env Env, napi_value Object, const std::string& Name,
                            napi_value Getter, napi_value Setter)
        {
            napi_value Global;
            Check(napi_get_global(Env, &Global), "napi_get_global");
            napi_value ObjectConstructor = GetProperty(Env, Global, "Object");
            napi_value DefineProperty = GetProperty(Env, ObjectConstructor, "defineProperty");
            napi_value Descriptor;
            Check(napi_create_object(Env, &Descriptor), "napi_create_object accessor descriptor");
            SetProperty(Env, Descriptor, "get", Getter);
            if (Setter)
                SetProperty(Env, Descriptor, "set", Setter);
            napi_value Enumerable;
            Check(napi_get_boolean(Env, true, &Enumerable), "napi_get_boolean");
            SetProperty(Env, Descriptor, "enumerable", Enumerable);
            napi_value Configurable;
            Check(napi_get_boolean(Env, false, &Configurable), "napi_get_boolean");
            SetProperty(Env, Descriptor, "configurable", Configurable);
            napi_value Args[3] = {Object, String(Env, Name), Descriptor};
            Check(napi_call_function(Env, ObjectConstructor, DefineProperty, 3, Args, nullptr),
                  "napi_call_function Object.defineProperty");
        }

        void DefineProperty(napi_env Env, napi_value Object, const std::string& Name,
                            const std::shared_ptr<Runtime>& Runtime, const TypeExport* Type,
                            const Property* Property, const TypeInfo* NativeType,
                            const PropertyInfo* NativeProperty)
        {
            ExternalData* GetterData = MakeData(Runtime, nullptr, Type, nullptr, Property);
            GetterData->NativeType = NativeType;
            GetterData->NativeProperty = NativeProperty;
            napi_value Getter;
            Check(napi_create_function(Env, Name.c_str(), Name.size(), PropertyGetter, GetterData, &Getter),
                  "napi_create_function property getter");
            OwnCallbackData(Env, Getter, GetterData);
            napi_value Setter = nullptr;
            if (!Property->ReadOnly)
            {
                ExternalData* SetterData = MakeData(Runtime, nullptr, Type, nullptr, Property);
                SetterData->NativeType = NativeType;
                SetterData->NativeProperty = NativeProperty;
                Check(napi_create_function(Env, Name.c_str(), Name.size(), PropertySetter, SetterData, &Setter),
                      "napi_create_function property setter");
                OwnCallbackData(Env, Setter, SetterData);
            }
            DefineAccessor(Env, Object, Name, Getter, Setter);
        }

        void DefineStatic(napi_env Env, napi_value Object, const StaticValue& Value,
                          const std::shared_ptr<Runtime>& Runtime)
        {
            const auto Dot = Value.Name.rfind('.');
            const auto Name = Value.Name.substr(Dot == std::string::npos ? 0 : Dot + 1);
            ExternalData* GetterData = MakeData(Runtime, nullptr, nullptr, nullptr, nullptr, &Value);
            napi_value Getter;
            Check(napi_create_function(Env, Name.c_str(), Name.size(), StaticGetter, GetterData, &Getter),
                  "napi_create_function static getter");
            OwnCallbackData(Env, Getter, GetterData);
            napi_value Setter = nullptr;
            if (!Value.ReadOnly)
            {
                ExternalData* SetterData = MakeData(Runtime, nullptr, nullptr, nullptr, nullptr, &Value);
                Check(napi_create_function(Env, Name.c_str(), Name.size(), StaticSetter, SetterData, &Setter),
                      "napi_create_function static setter");
                OwnCallbackData(Env, Setter, SetterData);
            }
            DefineAccessor(Env, Object, Name, Getter, Setter);
        }

        napi_value InstallType(napi_env Env, const std::shared_ptr<Runtime>& Runtime, const TypeExport& Export)
        {
            const auto* Native = RequireType(*Runtime, Export.NativeType);
            if (Export.Kind == TypeKind::Enum)
            {
                napi_value Object;
                Check(napi_create_object(Env, &Object), "napi_create_object enum");
                for (const auto& Entry : Native->EnumEntries)
                {
                    napi_value Name = String(Env, Entry.Name);
                    napi_property_descriptor Descriptor{Entry.Name.c_str(), nullptr, nullptr, nullptr,
                                                        nullptr, Name, napi_enumerable, nullptr};
                    Check(napi_define_properties(Env, Object, 1, &Descriptor),
                          "napi_define_properties enum");
                }
                return Object;
            }
            if (Export.Kind == TypeKind::Struct)
            {
                napi_value Object;
                Check(napi_create_object(Env, &Object), "napi_create_object struct");
                for (const auto& Method : Export.Methods)
                {
                    const auto* NativeMethod = FindMethod(*Runtime, Native, Method.NativeName, Method.Signature);
                    if (NativeMethod && NativeMethod->bStatic)
                    {
                        if (!Method.InvokeObject)
                            throw std::runtime_error("Static struct method has no object invoke adapter");
                        DefineMethod(Env, Object, Method.Name, Runtime, &Export, &Method, Native, NativeMethod);
                    }
                }
                for (const auto& Property : Export.Properties)
                {
                    const auto* NativeProperty = FindProperty(*Runtime, Native, Property.NativeName);
                    if (NativeProperty && NativeProperty->bStatic)
                    {
                        if (!Property.ReadObject)
                            throw std::runtime_error("Static struct property has no object accessor");
                        DefineProperty(Env, Object, Property.Name, Runtime, &Export, &Property, Native, NativeProperty);
                    }
                }
                return Object;
            }

            ExternalData* Data = MakeData(Runtime, nullptr, &Export);
            Data->NativeType = Native;
            napi_value Constructor;
            Check(napi_create_function(Env, Export.Name.c_str(), Export.Name.size(), ConstructCallback,
                                       Data, &Constructor), "napi_create_function constructor");
            OwnCallbackData(Env, Constructor, Data);
            napi_value Prototype;
            Check(napi_create_object(Env, &Prototype), "napi_create_object prototype");
            SetProperty(Env, Prototype, "constructor", Constructor);
            napi_property_descriptor DisposeDescriptor{"dispose", nullptr, DisposeCallback, nullptr, nullptr,
                                                       nullptr, napi_enumerable, nullptr};
            Check(napi_define_properties(Env, Prototype, 1, &DisposeDescriptor),
                  "napi_define_properties dispose");
            napi_value Global;
            Check(napi_get_global(Env, &Global), "napi_get_global");
            napi_value Symbol = GetProperty(Env, Global, "Symbol");
            napi_value DisposeSymbol = GetProperty(Env, Symbol, "dispose");
            if (!IsUndefined(Env, DisposeSymbol))
            {
                napi_property_descriptor Descriptor{nullptr, DisposeSymbol, DisposeCallback, nullptr, nullptr,
                                                    nullptr, napi_default, nullptr};
                Check(napi_define_properties(Env, Prototype, 1, &Descriptor),
                      "napi_define_properties Symbol.dispose");
            }
            for (const auto& Method : Export.Methods)
            {
                const auto* NativeMethod = FindMethod(*Runtime, Native, Method.NativeName, Method.Signature);
                if (NativeMethod && NativeMethod->bStatic)
                    DefineMethod(Env, Constructor, Method.Name, Runtime, &Export, &Method, Native, NativeMethod);
                else
                    DefineMethod(Env, Prototype, Method.Name, Runtime, &Export, &Method, Native, NativeMethod);
            }
            for (const auto& Property : Export.Properties)
            {
                const auto* NativeProperty = FindProperty(*Runtime, Native, Property.NativeName);
                if (NativeProperty && NativeProperty->bStatic)
                    DefineProperty(Env, Constructor, Property.Name, Runtime, &Export, &Property, Native, NativeProperty);
                else
                    DefineProperty(Env, Prototype, Property.Name, Runtime, &Export, &Property, Native, NativeProperty);
            }
            SetProperty(Env, Constructor, "prototype", Prototype);
            Check(napi_create_reference(Env, Constructor, 0, &Runtime->Constructors[Native->Name]),
                  "napi_create_reference type");
            return Constructor;
        }

        void SetExport(napi_env Env, napi_value Exports, const std::string& Name, napi_value Value)
        {
            std::size_t Begin = 0;
            napi_value Parent = Exports;
            while (true)
            {
                const auto Dot = Name.find('.', Begin);
                const auto Part = Name.substr(Begin, Dot == std::string::npos ? std::string::npos : Dot - Begin);
                if (Dot == std::string::npos)
                {
                    if (HasOwn(Env, Parent, Part))
                        throw std::runtime_error("Duplicate JS export '" + Name + "'");
                    SetProperty(Env, Parent, Part, Value);
                    return;
                }
                napi_value Next = HasOwn(Env, Parent, Part) ? GetProperty(Env, Parent, Part) : Undefined(Env);
                if (IsUndefined(Env, Next))
                {
                    Check(napi_create_object(Env, &Next), "napi_create_object namespace");
                    SetProperty(Env, Parent, Part, Next);
                }
                const auto Kind = KindOf(Env, Next);
                if (Kind != napi_object && Kind != napi_function)
                    throw std::runtime_error("JS export namespace conflict at '" + Name + "'");
                Parent = Next;
                Begin = Dot + 1;
            }
        }
    }

    RegistrationResult Export(Registry& Source, napi_env Env, napi_value* Exports)
    {
        try
        {
            if (!Env || !Exports)
                return std::unexpected("Invalid N-API export arguments");
            auto RuntimeState = std::make_shared<Runtime>(Source);
            RuntimeState->Env = Env;
            Check(napi_wrap(Env, *Exports, new ModuleData{RuntimeState}, FinalizeModule, nullptr, nullptr),
                  "napi_wrap exports");
            for (const auto& Type : RuntimeState->Types.TypeExports())
                SetExport(Env, *Exports, Type.Name, InstallType(Env, RuntimeState, Type));
            for (const auto& Function : RuntimeState->Types.Functions())
            {
                ExternalData* Data = MakeData(RuntimeState, &Function);
                napi_value Callback;
                Check(napi_create_function(Env, Function.Name.c_str(), Function.Name.size(),
                                           FunctionCallback, Data, &Callback), "napi_create_function export");
                OwnCallbackData(Env, Callback, Data);
                SetExport(Env, *Exports, Function.Name, Callback);
            }
            for (const auto& Value : RuntimeState->Types.StaticValues())
            {
                // Define on the final path component while preserving nested namespaces.
                const auto Dot = Value.Name.rfind('.');
                napi_value Parent = *Exports;
                if (Dot != std::string::npos)
                {
                    const auto Path = Value.Name.substr(0, Dot);
                    std::size_t Begin = 0;
                    while (true)
                    {
                        const auto End = Path.find('.', Begin);
                        const auto Part = Path.substr(Begin, End == std::string::npos ? std::string::npos : End - Begin);
                        napi_value Next = HasOwn(Env, Parent, Part) ? GetProperty(Env, Parent, Part) : Undefined(Env);
                        if (IsUndefined(Env, Next))
                        {
                            Check(napi_create_object(Env, &Next), "napi_create_object static namespace");
                            SetProperty(Env, Parent, Part, Next);
                        }
                        Parent = Next;
                        if (End == std::string::npos)
                            break;
                        Begin = End + 1;
                    }
                }
                if (HasOwn(Env, Parent, Value.Name.substr(Dot == std::string::npos ? 0 : Dot + 1)))
                    throw std::runtime_error("Duplicate JS static export '" + Value.Name + "'");
                DefineStatic(Env, Parent, Value, RuntimeState);
            }
            return {};
        }
        catch (const Error& StructuredError)
        {
            ThrowJsError(Env, StructuredError.Code, StructuredError.what());
            return std::unexpected(StructuredError.what());
        }
        catch (const std::exception& Exception)
        {
            ThrowJsError(Env, "INTERNAL_ERROR", Exception.what());
            return std::unexpected(Exception.what());
        }
        catch (...)
        {
            ThrowJsError(Env, "INTERNAL_ERROR", "Unknown C++ exception during Interop export");
            return std::unexpected("Unknown C++ exception during Interop export");
        }
    }
}
