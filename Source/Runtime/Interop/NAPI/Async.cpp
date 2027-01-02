#include "Internal.h"

#include <any>
#include <atomic>
#include <exception>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace AgentEngine::Interop::Detail
{
    namespace
    {
        struct AsyncState
        {
            std::shared_ptr<Runtime> Owner;
            std::shared_ptr<const Registry> Types;
            const AsyncFunction* Function = nullptr;
            const Method* MethodEntry = nullptr;
            const TypeExport* TypeEntry = nullptr;
            ConvertedArguments Args;
            NativeObject Receiver;
            std::any Result;
            std::string ErrorCode;
            std::string ErrorMessage;
            napi_deferred Deferred = nullptr;
            napi_async_work Work = nullptr;
            bool bMethod = false;
            std::atomic<bool> Settled{false};
        };

        bool HoldsCancelledToken(const std::any& Value)
        {
            const auto* Token = std::any_cast<AgentEngine::FCancellationToken>(&Value);
            return Token && Token->IsCancelled();
        }

        bool ArgumentsCancelled(const ConvertedArguments& Args)
        {
            for (const std::any& Value : Args.View())
            {
                if (HoldsCancelledToken(Value))
                    return true;
            }
            return false;
        }

        void AppendArgument(ConvertedArguments& Args, std::any Value)
        {
            if (Args.Extra.empty() && Args.Count < ConvertedArguments::InlineCapacity)
            {
                Args.Inline[Args.Count++] = std::move(Value);
                return;
            }
            if (Args.Extra.empty())
                Args.Extra.assign(Args.Inline.begin(), Args.Inline.begin() + static_cast<std::ptrdiff_t>(Args.Count));
            Args.Extra.push_back(std::move(Value));
            Args.Count = Args.Extra.size();
        }

        void PadCancellationArguments(ConvertedArguments& Args, std::span<const std::type_index> Types)
        {
            while (Args.Count < Types.size() &&
                   Types[Args.Count] == typeid(AgentEngine::FCancellationToken))
                AppendArgument(Args, AgentEngine::FCancellationToken{});
        }

        void ExecuteAsync(napi_env, void* Data)
        {
            auto* State = static_cast<AsyncState*>(Data);
            // 预取消也走异步完成回调，避免在把 Promise 交回 JS 之前同步 reject 造成未处理拒绝。
            if (ArgumentsCancelled(State->Args))
            {
                State->ErrorCode = "CANCELLED";
                State->ErrorMessage = "Operation cancelled";
                return;
            }
            try
            {
                if (State->bMethod)
                {
                    if (!State->MethodEntry || !State->MethodEntry->InvokeObject)
                        throw std::runtime_error("Missing async method adapter");
                    if (!State->Types)
                        throw std::runtime_error("Missing async type snapshot");
                    State->Result = State->MethodEntry->InvokeObject(*State->Types, State->Receiver,
                                                                     State->Args.View());
                }
                else
                {
                    if (!State->Function || !State->Function->Invoke)
                        throw std::runtime_error("Missing async function adapter");
                    State->Result = State->Function->Invoke(State->Args.View());
                }
            }
            catch (const Error& Exception)
            {
                State->ErrorCode = Exception.Code;
                State->ErrorMessage = Exception.what();
            }
            catch (const std::exception& Exception)
            {
                State->ErrorCode = "INTERNAL_ERROR";
                State->ErrorMessage = Exception.what();
            }
            catch (...)
            {
                State->ErrorCode = "INTERNAL_ERROR";
                State->ErrorMessage = "Unknown C++ exception in async function";
            }
            if (State->ErrorCode.empty() && ArgumentsCancelled(State->Args))
            {
                State->ErrorCode = "CANCELLED";
                State->ErrorMessage = "Operation cancelled";
            }
        }

        void RejectAsync(napi_env Env, AsyncState* State, std::string_view Code, std::string_view Message)
        {
            try
            {
                napi_value ErrorValue = CreateJsError(Env, Code, Message);
                napi_reject_deferred(Env, State->Deferred, ErrorValue);
            }
            catch (...)
            {
                try
                {
                    napi_throw_error(Env, nullptr, "Async work failed");
                }
                catch (...)
                {
                }
            }
        }

        void CompleteAsync(napi_env Env, napi_status Status, void* Data)
        {
            auto* State = static_cast<AsyncState*>(Data);
            try
            {
                if (State->Settled.exchange(true, std::memory_order_acq_rel))
                {
                    napi_delete_async_work(Env, State->Work);
                    delete State;
                    return;
                }
                const bool bEnvAlive = State->Owner && State->Owner->EnvAlive.load(std::memory_order_acquire);
                const bool bInvokeJs = Status == napi_ok && bEnvAlive;
                // Worker 已经返回。先摘掉 abort 监听器再销毁临时 source，避免结算 Promise 时用户代码仍看到监听器。
                for (auto& Bridge : State->Args.CancellationBridges)
                    Bridge.Release(bInvokeJs);
                if (!bInvokeJs)
                {
                    // 只释放 deferred 保留的 Promise 引用；不构造错误对象，也不执行用户回调。
                    napi_value Undefined = nullptr;
                    if (napi_get_undefined(Env, &Undefined) == napi_ok)
                        napi_reject_deferred(Env, State->Deferred, Undefined);
                    napi_delete_async_work(Env, State->Work);
                    delete State;
                    return;
                }
                if (Status != napi_ok && State->ErrorCode.empty())
                {
                    State->ErrorCode = "INTERNAL_ERROR";
                    State->ErrorMessage = Status == napi_cancelled ? "Async work was cancelled" : "Async work failed";
                }
                if (!State->ErrorCode.empty())
                {
                    RejectAsync(Env, State, State->ErrorCode, State->ErrorMessage);
                }
                else
                {
                    try
                    {
                        napi_value Result = ToJS(Env, *State->Owner, State->Result);
                        napi_resolve_deferred(Env, State->Deferred, Result);
                    }
                    catch (const JsErrorPending&)
                    {
                        napi_value Exception = nullptr;
                        napi_get_and_clear_last_exception(Env, &Exception);
                        if (Exception)
                            napi_reject_deferred(Env, State->Deferred, Exception);
                        else
                            RejectAsync(Env, State, "INTERNAL_ERROR", "Async result conversion failed");
                    }
                    catch (const Error& Exception)
                    {
                        RejectAsync(Env, State, Exception.Code, Exception.what());
                    }
                    catch (const std::exception& Exception)
                    {
                        RejectAsync(Env, State, "INTERNAL_ERROR", Exception.what());
                    }
                    catch (...)
                    {
                        RejectAsync(Env, State, "INTERNAL_ERROR", "Unknown async completion error");
                    }
                }
            }
            catch (...)
            {
                RejectAsync(Env, State, "INTERNAL_ERROR", "Unknown async completion error");
            }
            napi_delete_async_work(Env, State->Work);
            delete State;
        }

        napi_value BeginAsync(napi_env Env, std::unique_ptr<AsyncState> State)
        {
            napi_value Promise = nullptr;
            napi_deferred Deferred = nullptr;
            Check(napi_create_promise(Env, &Deferred, &Promise), "napi_create_promise");
            State->Deferred = Deferred;
            napi_value ResourceName = String(Env, "AgentEngineAsyncWork");
            const napi_status Created = napi_create_async_work(
                Env, nullptr, ResourceName, ExecuteAsync, CompleteAsync, State.get(), &State->Work);
            if (Created != napi_ok)
            {
                napi_reject_deferred(Env, Deferred, CreateJsError(Env, "INTERNAL_ERROR", "napi_create_async_work failed"));
                Check(Created, "napi_create_async_work");
            }
            napi_status Status = napi_queue_async_work(Env, State->Work);
            if (Status != napi_ok)
            {
                napi_delete_async_work(Env, State->Work);
                State->Work = nullptr;
                napi_reject_deferred(Env, Deferred, CreateJsError(Env, "INTERNAL_ERROR", "napi_queue_async_work failed"));
                throw std::runtime_error("napi_queue_async_work failed");
            }
            State.release();
            return Promise;
        }
    }

    napi_value AsyncFunctionCallback(napi_env Env, napi_callback_info Info)
    {
        return CallbackResult(Env, Info, [&]() -> napi_value {
            CallbackArgs CallArgs;
            ReadCallbackArgs(Env, Info, CallArgs);
            ExternalData& Data = *CallArgs.Data;
            auto Runtime = Data.Owner;
            if (!Data.AsyncFunctionEntry)
                throw std::runtime_error("Missing async function description");
            const auto& Function = *Data.AsyncFunctionEntry;
            std::size_t Count = CallArgs.Count;
            napi_value* Values = CallArgs.Values;
            const std::size_t Required = Function.RequiredArguments == AsyncFunction::FullArguments
                ? Function.Parameters.size() : Function.RequiredArguments;
            while (Count > Required && IsUndefined(Env, Values[Count - 1]))
                --Count;
            if (Count < Required || Count > Function.Parameters.size())
                throw std::runtime_error("Argument count mismatch for async function '" + Function.Name + "'");
            auto Converted = ConvertArguments(Env, *Runtime, Function.Parameters, Count, Values,
                                              Function.ParameterNames, /*bRetainLifetimes=*/true);
            PadCancellationArguments(Converted, Function.Parameters);
            auto State = std::make_unique<AsyncState>();
            State->Owner = Runtime;
            State->Types = Runtime->SnapshotTypes();
            State->Function = &Function;
            State->Args = std::move(Converted);
            State->bMethod = false;
            return BeginAsync(Env, std::move(State));
        });
    }

    napi_value AsyncMethodCallback(napi_env Env, napi_callback_info Info)
    {
        return CallbackResult(Env, Info, [&]() -> napi_value {
            CallbackArgs CallArgs;
            ReadCallbackArgs(Env, Info, CallArgs);
            ExternalData& Data = *CallArgs.Data;
            auto Runtime = Data.Owner;
            if (!Data.TypeEntry || !Data.MethodEntry)
                throw std::runtime_error("Missing async method description");
            const auto* NativeMethod = Data.NativeMethod;
            if (!NativeMethod)
                throw std::runtime_error("Missing native async method description");
            std::size_t Count = CallArgs.Count;
            napi_value* Values = CallArgs.Values;
            std::size_t Minimum = NativeMethod->RequiredArguments;
            while (Minimum > 0 &&
                   NativeMethod->ParameterTypes[Minimum - 1] == typeid(AgentEngine::FCancellationToken))
                --Minimum;
            while (Count > Minimum && IsUndefined(Env, Values[Count - 1]))
                --Count;
            if (Count < Minimum || Count > NativeMethod->ParameterTypes.size())
                throw std::runtime_error("Argument count mismatch for method '" + Data.MethodEntry->Name + "'");
            PreparedMethodCall Prepared;
            if (!NativeMethod->bStatic)
            {
                Prepared.Instance = &GetObject(Env, CallArgs.This);
                if (Prepared.Instance->Borrow)
                    throw Error("INVALID_VALUE",
                                "Temporary borrowed object from a cross-thread override cannot be passed to an async call");
                if (Prepared.Instance->ScriptProxy && Data.MethodEntry->PureVirtual)
                    throw Error("INVALID_VALUE", "Pure virtual method cannot be called directly");
                Prepared.Receiver = Prepared.Instance->Native;
                Prepared.Receiver.Owned.reset();
                Prepared.Receiver.Lifetime = Prepared.Instance->Owned;
                const std::type_index TargetType = Data.NativeType ? Data.NativeType->NativeType
                                                                   : Data.TypeEntry->NativeType;
                if (Prepared.Receiver.Type != TargetType)
                {
                    auto Upcast = Runtime->Types().Types().Upcast(
                        Prepared.Receiver.Type, Prepared.Receiver.Pointer, Prepared.Receiver.ReadOnly, TargetType);
                    if (!Upcast)
                        throw Error("INVALID_VALUE", "Class object type mismatch");
                    Prepared.Receiver.Pointer = Upcast->Address();
                    Prepared.Receiver.Type = TargetType;
                }
            }
            Prepared.Args = ConvertArguments(Env, *Runtime, NativeMethod->ParameterTypes, Count, Values,
                                             Data.MethodEntry->ParameterNames, /*bRetainLifetimes=*/true);
            if (!NativeMethod->bStatic &&
                (Prepared.Instance->Disposed || !Prepared.Instance->Native.Pointer))
                DisposedError(Env);
            PadCancellationArguments(Prepared.Args, NativeMethod->ParameterTypes);
            auto State = std::make_unique<AsyncState>();
            State->Owner = Runtime;
            State->Types = Runtime->SnapshotTypes();
            State->MethodEntry = Data.MethodEntry;
            State->TypeEntry = Data.TypeEntry;
            State->Args = std::move(Prepared.Args);
            State->Receiver = std::move(Prepared.Receiver);
            State->bMethod = true;
            return BeginAsync(Env, std::move(State));
        });
    }
}
