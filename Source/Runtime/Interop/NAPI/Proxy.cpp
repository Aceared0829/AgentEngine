#include "Internal.h"

#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace AgentEngine::Interop::Detail
{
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
}
