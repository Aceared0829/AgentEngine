#pragma once

#include <AgentEngine/Interop/Registry.h>
#include <node_api.h>

#include <any>
#include <array>
#include <compare>
#include <cstddef>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <typeindex>
#include <typeinfo>
#include <unordered_map>
#include <utility>
#include <vector>

namespace AgentEngine::Interop::Detail
{
    struct JsErrorPending {};

    struct IdentityKey
    {
        const void* Pointer;
        std::type_index Type;
        bool ReadOnly;
        auto operator<=>(const IdentityKey&) const = default;
    };

    struct Runtime : std::enable_shared_from_this<Runtime>
    {
        explicit Runtime(Registry Source);
        ~Runtime();

        Registry Types;
        napi_env Env = nullptr;
        std::map<IdentityKey, napi_ref> Identity;
        std::map<std::string, napi_ref, std::less<>> Constructors;
        std::unordered_map<std::type_index, const TypeInfo*> NativeTypes;
        std::unordered_map<std::type_index, const TypeExport*> TypeExports;
        std::unordered_map<std::type_index, const DelegateDescriptor*> Delegates;
        bool FastScalars = false;
        std::thread::id Thread{};
        ScriptDispatcherPtr Dispatcher;
        napi_ref DelegateHandleConstructor = nullptr;
        napi_ref DelegateConstructor = nullptr;
        napi_ref MulticastDelegateConstructor = nullptr;
        napi_ref EventDelegateConstructor = nullptr;
    };

    struct DelegateRecord
    {
        std::shared_ptr<Runtime> Owner;
        std::shared_ptr<void> State;
        const DelegateDescriptor* Descriptor = nullptr;
    };

    struct DelegateHandleRecord
    {
        std::shared_ptr<Runtime> Owner;
        std::shared_ptr<void> State;
        const DelegateDescriptor* Descriptor = nullptr;
        FDelegateHandle Handle;
        bool Disposed = false;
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
        const AsyncFunction* AsyncFunctionEntry = nullptr;
        const TypeExport* TypeEntry = nullptr;
        const Method* MethodEntry = nullptr;
        const Property* PropertyEntry = nullptr;
        const StaticValue* StaticEntry = nullptr;
        const TypeInfo* NativeType = nullptr;
        const MethodInfo* NativeMethod = nullptr;
        const PropertyInfo* NativeProperty = nullptr;
    };

    struct ModuleData
    {
        std::shared_ptr<Runtime> Owner;
    };

    struct CallbackArgs
    {
        ExternalData* Data = nullptr;
        napi_value This = nullptr;
        std::array<napi_value, 8> Inline{};
        std::vector<napi_value> Extra;
        std::size_t Count = 0;
        napi_value* Values = nullptr;
    };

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

    void Check(napi_status Status, std::string_view Operation);
    void FinalizeExternal(napi_env Env, void* Data, void*);
    void FinalizeModule(napi_env Env, void* Data, void*);
    ExternalData* MakeData(const std::shared_ptr<Runtime>& Runtime,
                           const Function* Function = nullptr, const TypeExport* Type = nullptr,
                           const Method* Method = nullptr, const Property* Property = nullptr,
                           const StaticValue* StaticValue = nullptr);
    void OwnCallbackData(napi_env Env, napi_value Object, ExternalData* Data);
    ExternalData& GetCallbackData(napi_env Env, napi_callback_info Info);
    void ReadCallbackArgs(napi_env Env, napi_callback_info Info, CallbackArgs& Args);
    napi_value GetThis(napi_env Env, napi_callback_info Info);
    napi_value Undefined(napi_env Env);
    napi_value Null(napi_env Env);
    napi_value String(napi_env Env, std::string_view Value);
    inline napi_valuetype KindOf(napi_env Env, napi_value Value)
    {
        napi_valuetype Kind;
        Check(napi_typeof(Env, Value, &Kind), "napi_typeof");
        return Kind;
    }
    inline bool IsUndefined(napi_env Env, napi_value Value) { return KindOf(Env, Value) == napi_undefined; }
    inline bool IsNull(napi_env Env, napi_value Value) { return KindOf(Env, Value) == napi_null; }

    /** 返回 NUL 结尾的键；调用方传入字面量或 std::string 时走无分配快路径。 */
    inline const char* NulString(std::string_view Name, std::string& Storage)
    {
        if (Name.empty())
            return "";
        if (Name.data()[Name.size()] == '\0')
            return Name.data();
        Storage.assign(Name);
        return Storage.c_str();
    }
    bool HasOwn(napi_env Env, napi_value Object, std::string_view Name);
    napi_value GetProperty(napi_env Env, napi_value Object, std::string_view Name);
    void SetProperty(napi_env Env, napi_value Object, std::string_view Name, napi_value Value);
    void ThrowJsError(napi_env Env, std::string_view Code, std::string_view Message,
                      std::string_view Name = "AgentError", bool bTypeError = false);
    [[noreturn]] void TypeError(napi_env Env, const std::string& Message);
    std::string GetString(napi_env Env, napi_value Value);
    std::vector<std::string> OwnKeys(napi_env Env, napi_value Object);
    const TypeInfo* FindType(Runtime& Runtime, std::type_index Type);
    bool IsInstanceOf(napi_env Env, napi_value Value, std::string_view GlobalName);
    napi_value ArrayFrom(napi_env Env, napi_value Iterable);
    napi_value NewGlobalInstance(napi_env Env, std::string_view GlobalName);
    const TypeInfo* RequireType(Runtime& Runtime, std::type_index Type);
    const TypeExport* FindExport(Runtime& Runtime, const TypeInfo* Native);
    const PropertyInfo* FindProperty(Runtime& Runtime, const TypeInfo* Type, std::string_view Name);
    const MethodInfo* FindMethod(Runtime& Runtime, const TypeInfo* Type, std::string_view Name,
                                 std::string_view Signature);
    const char* ReflectionMessage(ReflectionError Error);

    napi_value WrapObject(napi_env Env, Runtime& Runtime, const NativeObject& Native);
    napi_value ToJS(napi_env Env, Runtime& Runtime, const std::any& Value);
    std::any ToNative(napi_env Env, Runtime& Runtime, napi_value Value, std::type_index Type);
    std::any ToNativeWithContext(napi_env Env, Runtime& Runtime, napi_value Value, std::type_index Type,
                                 std::string_view Context);
    ConvertedArguments ConvertArguments(napi_env Env, Runtime& Runtime,
                                        std::span<const std::type_index> Types,
                                        std::size_t Count, napi_value* Values,
                                        std::span<const std::string> Names = {});
    [[noreturn]] void DisposedError(napi_env Env);
    ObjectRecord& GetObject(napi_env Env, napi_value Object);
    napi_value ConstructCallback(napi_env Env, napi_callback_info Info);
    napi_value AsyncFunctionCallback(napi_env Env, napi_callback_info Info);
    napi_value AsyncMethodCallback(napi_env Env, napi_callback_info Info);
    napi_value CreateJsError(napi_env Env, std::string_view Code, std::string_view Message,
                             std::string_view Name = "AgentError", bool bTypeError = false);
    std::shared_ptr<ScriptDispatcher> CreateScriptDispatcher(napi_env Env);
    napi_value WrapDelegate(napi_env Env, Runtime& Runtime, const NativeDelegate& Native);
    napi_value WrapDelegateHandle(napi_env Env, Runtime& Runtime, const std::shared_ptr<void>& State,
                                  const DelegateDescriptor& Descriptor, FDelegateHandle Handle);
    std::any ToNativeDelegate(napi_env Env, Runtime& Runtime, napi_value Value, const DelegateDescriptor& Descriptor);
    void ExportDelegateClasses(napi_env Env, napi_value* Exports, const std::shared_ptr<Runtime>& Runtime);
    void ClearPendingException(napi_env Env);
    [[noreturn]] void ThrowPendingException(napi_env Env, std::string_view Context);
    void SetExport(napi_env Env, napi_value Exports, const std::string& Name, napi_value Value);
    napi_value DisposeCallback(napi_env Env, napi_callback_info Info);
    std::shared_ptr<ProxyState> MakeProxyState(napi_env Env, const std::shared_ptr<Runtime>& Owner,
                                               const TypeExport* Export, napi_value Object);

    inline napi_value CallbackResult(napi_env Env, napi_callback_info, auto&& Body)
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
}
