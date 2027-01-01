#include "Internal.h"

#include <any>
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
        };

        void ExecuteAsync(napi_env, void* Data)
        {
            auto* State = static_cast<AsyncState*>(Data);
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

        napi_value BeginAsync(napi_env Env, AsyncState* State)
        {
            napi_value Promise = nullptr;
            napi_deferred Deferred = nullptr;
            Check(napi_create_promise(Env, &Deferred, &Promise), "napi_create_promise");
            State->Deferred = Deferred;
            napi_value ResourceName = String(Env, "AgentEngineAsyncWork");
            Check(napi_create_async_work(Env, nullptr, ResourceName, ExecuteAsync, CompleteAsync, State, &State->Work),
                  "napi_create_async_work");
            napi_status Status = napi_queue_async_work(Env, State->Work);
            if (Status != napi_ok)
            {
                napi_delete_async_work(Env, State->Work);
                delete State;
                throw std::runtime_error("napi_queue_async_work failed");
            }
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
            auto* State = new AsyncState;
            State->Owner = Runtime;
            State->Types = Runtime->SnapshotTypes();
            State->Function = &Function;
            State->Args = std::move(Converted);
            State->bMethod = false;
            return BeginAsync(Env, State);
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
            auto Prepared = PrepareMethodCall(Env, *Runtime, CallArgs, *Data.TypeEntry,
                                              *Data.MethodEntry, *NativeMethod, /*bRetainLifetimes=*/true,
                                              Data.NativeType);
            auto* State = new AsyncState;
            State->Owner = Runtime;
            State->Types = Runtime->SnapshotTypes();
            State->MethodEntry = Data.MethodEntry;
            State->TypeEntry = Data.TypeEntry;
            State->Args = std::move(Prepared.Args);
            State->Receiver = std::move(Prepared.Receiver);
            State->bMethod = true;
            return BeginAsync(Env, State);
        });
    }
}
