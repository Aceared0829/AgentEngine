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
                                    std::string_view Context, std::string_view Detail = {})
    {
        std::string Storage;
        const char* Key = NulString(Name, Storage);
        napi_value Result = nullptr;
        napi_status Status = napi_get_named_property(Env, Object, Key, &Result);
        if (Status == napi_pending_exception)
            ThrowPendingException(Env, Context);
        if (Status != napi_ok || !Result)
        {
            std::string Description(Context);
            if (!Detail.empty())
            {
                Description += " '";
                Description.append(Detail);
                Description += "'";
            }
            throw Error("COMMAND_FAILED",
                        Description + ": failed to read property '" + std::string(Name) + "'");
        }
        return Result;
    }

    struct ProxyContext
    {
        napi_env Env = nullptr;
        napi_ref WeakObject = nullptr;
        std::shared_ptr<Runtime> Owner;
        const TypeExport* Export = nullptr;
        std::thread::id Thread{};
        napi_ref BasePrototypeRef = nullptr;
        std::unordered_map<std::string_view, const Method*> Methods;
        std::atomic<bool> Alive{true};
        std::weak_ptr<std::atomic<std::size_t>> ActiveCounter;
    };

    struct ProxyActiveGuard
    {
        std::shared_ptr<std::atomic<std::size_t>> Counter;
        explicit ProxyActiveGuard(std::shared_ptr<std::atomic<std::size_t>> InCounter)
            : Counter(std::move(InCounter))
        {
            if (Counter)
                Counter->fetch_add(1, std::memory_order_relaxed);
        }
        ~ProxyActiveGuard()
        {
            if (Counter)
                Counter->fetch_sub(1, std::memory_order_relaxed);
        }
        ProxyActiveGuard(const ProxyActiveGuard&) = delete;
        ProxyActiveGuard& operator=(const ProxyActiveGuard&) = delete;
    };

    struct ScopedBorrowScope
    {
        std::shared_ptr<BorrowScope> Previous;
        std::shared_ptr<BorrowScope> Scope;
        explicit ScopedBorrowScope(std::shared_ptr<BorrowScope> InScope)
            : Previous(GetCurrentBorrowScope()), Scope(std::move(InScope))
        {
            SetCurrentBorrowScope(Scope);
        }
        ~ScopedBorrowScope()
        {
            SetCurrentBorrowScope(std::move(Previous));
            if (Scope)
                Scope->Invalidate();
        }
        ScopedBorrowScope(const ScopedBorrowScope&) = delete;
        ScopedBorrowScope& operator=(const ScopedBorrowScope&) = delete;
    };

    struct ProxyHolder
    {
        std::shared_ptr<ProxyContext> Context;
    };

    struct ProxyInvokeOutcome
    {
        bool Invoked = false;
        std::any Value;
    };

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

    bool ProxyHasOverrideOnScriptThread(ProxyContext& Context, std::string_view Name);
    std::any ProxyInvokeOnScriptThread(ProxyContext& Context, std::string_view Name,
                                       std::span<const std::any> Args, bool* bInvoked);

    bool ProxyHasOverride(void* RawContext, std::string_view Name)
    {
        auto* Holder = static_cast<ProxyHolder*>(RawContext);
        if (!Holder || !Holder->Context || !Holder->Context->Alive.load(std::memory_order_acquire))
            throw Error("DISPOSED_OBJECT", "Disposed class object");
        auto ContextPtr = Holder->Context;
        auto& Context = *ContextPtr;
        if (std::this_thread::get_id() != Context.Thread)
        {
            auto It = Context.Methods.find(Name);
            if (It == Context.Methods.end() || !It->second->ThreadSafe)
                throw Error("INTERNAL_ERROR",
                            "TypeScript override inspection from another thread is not supported");
            std::string NameCopy(Name);
            auto Result = Context.Owner->Dispatcher->InvokeSync(
                [ContextPtr, NameCopy = std::move(NameCopy)]() -> std::any
                {
                    if (!ContextPtr->Alive.load(std::memory_order_acquire))
                        throw Error("DISPOSED_OBJECT", "Disposed class object");
                    return std::any(ProxyHasOverrideOnScriptThread(*ContextPtr, NameCopy));
                });
            if (!Result)
                throw Result.error();
            return std::any_cast<bool>(*Result);
        }
        return ProxyHasOverrideOnScriptThread(Context, Name);
    }

    bool ProxyHasOverrideOnScriptThread(ProxyContext& Context, std::string_view Name)
    {
        if (!Context.Owner || !Context.Owner->EnvAlive.load(std::memory_order_acquire) ||
            !Context.WeakObject || !Context.BasePrototypeRef)
            throw Error("DISPOSED_OBJECT", "Disposed class object");
        napi_env Env = Context.Env;
        napi_ref WeakObject = Context.WeakObject;
        napi_value Object = ProxyObject(Env, WeakObject);
        napi_value Current = GetNamedPropertySafe(Env, Object, Name, "reading override", Name);
        napi_valuetype Kind = napi_undefined;
        if (napi_typeof(Env, Current, &Kind) != napi_ok)
            throw Error("COMMAND_FAILED", "Failed to inspect TypeScript override '" + std::string(Name) + "'");
        if (Kind != napi_function)
            return false;
        napi_value Prototype = nullptr;
        Check(napi_get_reference_value(Env, Context.BasePrototypeRef, &Prototype),
              "napi_get_reference_value base prototype");
        napi_value Base =
            GetNamedPropertySafe(Env, Prototype, Name, "reading base method", Name);
        bool bSame = false;
        napi_status Status = napi_strict_equals(Env, Current, Base, &bSame);
        if (Status != napi_ok)
            throw Error("COMMAND_FAILED", "Failed to compare TypeScript override '" + std::string(Name) + "'");
        return !bSame;
    }

    std::any ProxyInvoke(void* RawContext, std::string_view Name, std::span<const std::any> Args,
                         bool* bInvoked)
    {
        auto* Holder = static_cast<ProxyHolder*>(RawContext);
        if (!Holder || !Holder->Context || !Holder->Context->Alive.load(std::memory_order_acquire))
            throw Error("DISPOSED_OBJECT", "Disposed class object");
        auto ContextPtr = Holder->Context;
        auto& Context = *ContextPtr;
        if (std::this_thread::get_id() != Context.Thread)
        {
            auto It = Context.Methods.find(Name);
            if (It == Context.Methods.end() || !It->second->ThreadSafe)
                throw Error("INTERNAL_ERROR",
                            "TypeScript override invocation from another thread is not supported");
            std::string NameCopy(Name);
            ArgumentSnapshot ArgsSnapshot = SnapshotArguments(Args);
            auto ActiveRef = Context.ActiveCounter.lock();
            auto ActiveHold = ActiveRef ? std::make_shared<ProxyActiveGuard>(std::move(ActiveRef))
                                        : std::shared_ptr<ProxyActiveGuard>{};
            auto Borrow = std::make_shared<BorrowScope>();
            auto Result = Context.Owner->Dispatcher->InvokeSync(
                [ContextPtr, NameCopy = std::move(NameCopy),
                 ArgsSnapshot = std::move(ArgsSnapshot),
                 ActiveHold = std::move(ActiveHold), Borrow]() mutable -> std::any
                {
                    if (!ContextPtr->Alive.load(std::memory_order_acquire))
                        throw Error("DISPOSED_OBJECT", "Disposed class object");
                    ScopedBorrowScope ScopeGuard(Borrow);
                    ProxyInvokeOutcome Outcome;
                    Outcome.Value = ProxyInvokeOnScriptThread(*ContextPtr, NameCopy, ArgsSnapshot.Values,
                                                              &Outcome.Invoked);
                    return std::any(std::move(Outcome));
                });
            if (!Result)
            {
                // 超时或关闭后返回前，等待当前对借用对象的原生访问结束并永久标记失效，防止 UAF。
                Borrow->Invalidate();
                throw Result.error();
            }
            auto Outcome = std::any_cast<ProxyInvokeOutcome>(std::move(*Result));
            if (bInvoked)
                *bInvoked = Outcome.Invoked;
            return std::move(Outcome.Value);
        }
        return ProxyInvokeOnScriptThread(Context, Name, Args, bInvoked);
    }

    std::any ProxyInvokeOnScriptThread(ProxyContext& Context, std::string_view Name,
                                       std::span<const std::any> Args, bool* bInvoked)
    {
        if (!Context.Owner || !Context.Owner->EnvAlive.load(std::memory_order_acquire) ||
            !Context.WeakObject || !Context.BasePrototypeRef)
            throw Error("DISPOSED_OBJECT", "Disposed class object");
        napi_env Env = Context.Env;
        napi_ref WeakObject = Context.WeakObject;
        std::shared_ptr<Runtime> Owner = Context.Owner;
        if (bInvoked)
            *bInvoked = false;
        napi_value Object = ProxyObject(Env, WeakObject);
        napi_value Function =
            GetNamedPropertySafe(Env, Object, Name, "reading override", Name);
        napi_valuetype Kind = napi_undefined;
        if (napi_typeof(Env, Function, &Kind) != napi_ok)
            throw Error("COMMAND_FAILED", "Failed to inspect TypeScript override '" + std::string(Name) + "'");
        if (Kind != napi_function)
            return {};
        napi_value Prototype = nullptr;
        Check(napi_get_reference_value(Env, Context.BasePrototypeRef, &Prototype),
              "napi_get_reference_value base prototype");
        napi_value Base =
            GetNamedPropertySafe(Env, Prototype, Name, "reading base method", Name);
        bool bSame = false;
        napi_status CompareStatus = napi_strict_equals(Env, Function, Base, &bSame);
        if (CompareStatus != napi_ok)
            throw Error("COMMAND_FAILED", "Failed to compare TypeScript override '" + std::string(Name) + "'");
        if (bSame)
            return {};
        if (bInvoked)
            *bInvoked = true;
        auto MethodIt = Context.Methods.find(Name);
        const Method* Entry = MethodIt == Context.Methods.end() ? nullptr : MethodIt->second;
        if (!Entry)
            throw Error("INTERNAL_ERROR", "Unknown TypeScript override method '" + std::string(Name) + "'");
        std::array<napi_value, 8> Inline{};
        std::vector<napi_value> Extra;
        napi_value* Values = Inline.data();
        if (Args.size() > Inline.size())
        {
            Extra.resize(Args.size());
            Values = Extra.data();
        }
        try
        {
            for (std::size_t Index = 0; Index < Args.size(); ++Index)
                Values[Index] = ToJS(Env, *Owner, Args[Index]);
        }
        catch (const JsErrorPending&)
        {
            throw;
        }
        catch (...)
        {
            ClearPendingException(Env);
            throw;
        }
        napi_value Result = nullptr;
        napi_status Status =
            napi_call_function(Env, Object, Function, Args.size(), Values, &Result);
        if (Status == napi_pending_exception)
            ThrowPendingException(Env, "invoking TypeScript override '" + std::string(Name) + "'");
        if (Status != napi_ok)
            throw Error("COMMAND_FAILED",
                        "Failed to invoke TypeScript override '" + std::string(Name) + "' (napi_status " +
                            std::to_string(static_cast<int>(Status)) + ")");
        if (Entry->ReturnType == typeid(void))
            return {};
        try
        {
            return ToNativeWithContext(Env, *Owner, Result, Entry->ReturnType,
                                       "result of TypeScript override '" + std::string(Name) + "'");
        }
        catch (const JsErrorPending&)
        {
            throw;
        }
        catch (...)
        {
            ClearPendingException(Env);
            throw;
        }
    }

    void DestroyProxyContext(void* RawContext)
    {
        auto* Holder = static_cast<ProxyHolder*>(RawContext);
        if (!Holder)
            return;
        auto Context = std::move(Holder->Context);
        delete Holder;
        if (!Context)
            return;
        Context->Alive.store(false, std::memory_order_release);
        if (Context->Owner && Context->Owner->EnvAlive.load(std::memory_order_acquire) &&
            std::this_thread::get_id() == Context->Thread)
        {
            if (Context->WeakObject)
            {
                napi_delete_reference(Context->Env, Context->WeakObject);
                Context->WeakObject = nullptr;
            }
            if (Context->BasePrototypeRef)
            {
                napi_delete_reference(Context->Env, Context->BasePrototypeRef);
                Context->BasePrototypeRef = nullptr;
            }
        }
    }

    std::shared_ptr<ProxyState> MakeProxyState(napi_env Env, const std::shared_ptr<Runtime>& Owner,
                                               const TypeExport* Export, napi_value Object)
    {
        napi_ref Weak = nullptr;
        Check(napi_create_reference(Env, Object, 0, &Weak), "napi_create_reference proxy");
        napi_ref BasePrototypeRef = nullptr;
        try
        {
            napi_value Prototype = BasePrototype(Env, *Owner, *Export);
            Check(napi_create_reference(Env, Prototype, 1, &BasePrototypeRef),
                  "napi_create_reference base prototype");
        }
        catch (...)
        {
            if (Weak)
                napi_delete_reference(Env, Weak);
            throw;
        }
        auto Context = std::make_shared<ProxyContext>();
        Context->Env = Env;
        Context->WeakObject = Weak;
        Context->Owner = Owner;
        Context->Export = Export;
        Context->Thread = std::this_thread::get_id();
        Context->BasePrototypeRef = BasePrototypeRef;
        for (const auto& Method : Export->Methods)
            Context->Methods.emplace(Method.Name, &Method);
        auto* Holder = new ProxyHolder{Context};
        ProxyCallbacks Callbacks{&ProxyInvoke, &ProxyHasOverride, &DestroyProxyContext};
        try
        {
            auto State = std::make_shared<ProxyState>(Holder, Callbacks);
            Context->ActiveCounter = State->ActiveToken();
            return State;
        }
        catch (...)
        {
            DestroyProxyContext(Holder);
            throw;
        }
    }
}
