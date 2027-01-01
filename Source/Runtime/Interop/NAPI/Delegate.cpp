#include "Internal.h"

#include <array>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace AgentEngine::Interop::Detail
{
    namespace
    {
        struct MethodArguments
        {
            napi_value This = nullptr;
            std::array<napi_value, 8> Inline{};
            std::vector<napi_value> Extra;
            std::size_t Count = 0;
            napi_value* Values = nullptr;
        };

        void ReadMethodArguments(napi_env Env, napi_callback_info Info, MethodArguments& Args)
        {
            std::size_t Count = Args.Inline.size();
            napi_value This = nullptr;
            Check(napi_get_cb_info(Env, Info, &Count, Args.Inline.data(), &This, nullptr),
                  "napi_get_cb_info delegate");
            Args.This = This;
            if (Count > Args.Inline.size())
            {
                Args.Extra.resize(Count);
                std::size_t Actual = Count;
                Check(napi_get_cb_info(Env, Info, &Actual, Args.Extra.data(), &This, nullptr),
                      "napi_get_cb_info delegate arguments");
                Args.Values = Args.Extra.data();
                Args.Count = Actual;
            }
            else
            {
                Args.Values = Args.Inline.data();
                Args.Count = Count;
            }
        }

        DelegateRecord& GetDelegateRecord(napi_env Env, napi_value This)
        {
            if (KindOf(Env, This) != napi_object)
                throw Error("INVALID_VALUE", "Invalid delegate wrapper");
            DelegateRecord* Record = UnwrapTyped<DelegateRecord>(Env, This);
            if (!Record)
                throw Error("INVALID_VALUE", "Invalid delegate wrapper");
            return *Record;
        }

        DelegateHandleRecord& GetDelegateHandleRecord(napi_env Env, napi_value This)
        {
            if (KindOf(Env, This) != napi_object)
                throw Error("INVALID_VALUE", "Invalid delegate handle");
            DelegateHandleRecord* Record = UnwrapTyped<DelegateHandleRecord>(Env, This);
            if (!Record)
                throw Error("INVALID_VALUE", "Invalid delegate handle");
            return *Record;
        }

        void RequireAlive(const DelegateRecord& Record)
        {
            if (!Record.Descriptor || !Record.State || !Record.Descriptor->IsAlive(Record.State.get()))
                throw Error("DISPOSED_OBJECT", "Delegate is no longer alive");
        }

        napi_value RequireFunction(napi_env Env, const MethodArguments& Args, std::size_t Index)
        {
            if (Args.Count <= Index)
                throw Error("INVALID_VALUE", "Delegate method requires a function argument");
            napi_value Value = Args.Values[Index];
            if (KindOf(Env, Value) != napi_function)
                throw Error("INVALID_VALUE", "Delegate listener must be a function");
            return Value;
        }

        class JsDelegateCallback final : public DelegateCallback,
                                        public std::enable_shared_from_this<JsDelegateCallback>
        {
        public:
            JsDelegateCallback(napi_env InEnv, std::shared_ptr<Runtime> InOwner, napi_value Function,
                               std::vector<std::type_index> InParameterTypes, std::type_index InReturnType,
                               bool bInMulticast, bool bInThreadSafe)
                : Env(InEnv), Owner(std::move(InOwner)), ParameterTypes(std::move(InParameterTypes)),
                  ReturnType(InReturnType), Multicast(bInMulticast), ThreadSafe(bInThreadSafe),
                  Thread(std::this_thread::get_id())
            {
                Check(napi_create_reference(Env, Function, 1, &FunctionRef),
                      "napi_create_reference delegate callback");
                if (Owner)
                    Owner->DelegateCallbackRefs.insert(FunctionRef);
            }

            ~JsDelegateCallback() override
            {
                if (!FunctionRef)
                    return;
                napi_ref Ref = FunctionRef;
                FunctionRef = nullptr;
                if (std::this_thread::get_id() == Thread)
                {
                    if (Owner && Owner->EnvAlive.load(std::memory_order_acquire) &&
                        Owner->DelegateCallbackRefs.erase(Ref) > 0)
                        napi_delete_reference(Env, Ref);
                    return;
                }
                if (Owner && Owner->Dispatcher && Owner->EnvAlive.load(std::memory_order_acquire))
                {
                    auto OwnerCopy = Owner;
                    napi_env EnvCopy = Env;
                    OwnerCopy->Dispatcher->Post([OwnerCopy, EnvCopy, Ref]()
                    {
                        if (OwnerCopy->EnvAlive.load(std::memory_order_acquire) &&
                            OwnerCopy->DelegateCallbackRefs.erase(Ref) > 0)
                            napi_delete_reference(EnvCopy, Ref);
                    });
                }
            }

            std::any Invoke(std::span<const std::any> Args) override
            {
                if (!Owner || !Owner->EnvAlive.load(std::memory_order_acquire))
                    throw Error("DISPOSED_OBJECT", "Delegate callback environment was destroyed");
                if (std::this_thread::get_id() == Thread)
                    return InvokeOnScriptThread(Args);
                if (!Owner->Dispatcher)
                    throw Error("INTERNAL_ERROR", "Delegate has no script dispatcher");
                ArgumentSnapshot Snapshot = SnapshotArguments(Args);
                auto Self = shared_from_this();
                if (Multicast)
                {
                    Owner->Dispatcher->Post([Self, Snapshot = std::move(Snapshot)]() mutable
                    {
                        try
                        {
                            Self->InvokeOnScriptThread(Snapshot.Values);
                        }
                        catch (const JsErrorPending&)
                        {
                            FDelegateErrorContext Context{Self.get(), "", 0,
                                                           "JavaScript exception in delegate callback"};
                            AgentEngine::Detail::ReportDelegateError(Context, {});
                        }
                        catch (const Error& Exception)
                        {
                            FDelegateErrorContext Context{Self.get(), "", 0, Exception.what()};
                            AgentEngine::Detail::ReportDelegateError(Context, {});
                        }
                        catch (const std::exception& Exception)
                        {
                            FDelegateErrorContext Context{Self.get(), "", 0, Exception.what()};
                            AgentEngine::Detail::ReportDelegateError(Context, {});
                        }
                        catch (...)
                        {
                            FDelegateErrorContext Context{Self.get(), "", 0,
                                                           "unknown exception in posted delegate callback"};
                            AgentEngine::Detail::ReportDelegateError(Context, {});
                        }
                    });
                    return {};
                }
                if (!ThreadSafe)
                    throw Error("INTERNAL_ERROR",
                                "Delegate callback invoked from another thread is not supported; mark the delegate TSThreadSafe to enable InvokeSync");
                auto Result = Owner->Dispatcher->InvokeSync([Self, Snapshot = std::move(Snapshot)]() mutable -> std::any
                {
                    try
                    {
                        return Self->InvokeOnScriptThread(Snapshot.Values);
                    }
                    catch (const JsErrorPending&)
                    {
                        throw Error("INTERNAL_ERROR", "JavaScript exception in delegate callback");
                    }
                });
                if (!Result)
                    throw Result.error();
                return std::move(*Result);
            }

        private:
            std::any InvokeOnScriptThread(std::span<const std::any> Args)
            {
                if (std::this_thread::get_id() != Thread)
                    throw Error("INTERNAL_ERROR", "Delegate callback must run on the script thread");
                if (!Owner || !Owner->EnvAlive.load(std::memory_order_acquire) || !FunctionRef ||
                    !Owner->DelegateCallbackRefs.contains(FunctionRef))
                    throw Error("DISPOSED_OBJECT", "Delegate callback environment was destroyed");
                if (Args.size() != ParameterTypes.size())
                    throw Error("INVALID_VALUE", "Delegate argument count mismatch");
                napi_value Function = nullptr;
                Check(napi_get_reference_value(Env, FunctionRef, &Function),
                      "napi_get_reference_value delegate callback");
                if (!Function)
                    throw Error("DISPOSED_OBJECT", "Delegate callback was released");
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
                napi_status Status = napi_call_function(Env, Undefined(Env), Function, Args.size(), Values, &Result);
                if (Status == napi_pending_exception)
                    ThrowPendingException(Env, "delegate callback");
                if (Status != napi_ok)
                    throw Error("COMMAND_FAILED", "Failed to invoke delegate callback");
                if (ReturnType == typeid(void))
                    return {};
                try
                {
                    return ToNativeWithContext(Env, *Owner, Result, ReturnType, "delegate callback result");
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

            napi_env Env = nullptr;
            std::shared_ptr<Runtime> Owner;
            napi_ref FunctionRef = nullptr;
            std::vector<std::type_index> ParameterTypes;
            std::type_index ReturnType{typeid(void)};
            bool Multicast = false;
            bool ThreadSafe = false;
            std::thread::id Thread{};
        };

        void FinalizeDelegate(napi_env, void* Data, void*)
        {
            DeleteTyped<DelegateRecord>(Data);
        }

        void FinalizeDelegateHandle(napi_env, void* Data, void*)
        {
            DeleteTyped<DelegateHandleRecord>(Data);
        }

        napi_value DelegateConstructor(napi_env Env, napi_callback_info)
        {
            ThrowJsError(Env, "INVALID_VALUE",
                         "Delegate objects are created by native properties; pass a function literal or use an existing delegate",
                         "AgentError", false);
            return nullptr;
        }

        napi_value DelegateHandleConstructor(napi_env Env, napi_callback_info)
        {
            ThrowJsError(Env, "INVALID_VALUE", "DelegateHandle objects are returned by Delegate.add",
                         "AgentError", false);
            return nullptr;
        }

        napi_value DelegateBind(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                MethodArguments Args;
                ReadMethodArguments(Env, Info, Args);
                auto& Record = GetDelegateRecord(Env, Args.This);
                RequireAlive(Record);
                if (Record.Descriptor->Multicast)
                    throw Error("INVALID_VALUE", "Delegate.bind requires a single-cast delegate");
                napi_value Function = RequireFunction(Env, Args, 0);
                auto Callback = std::make_shared<JsDelegateCallback>(Env, Record.Owner, Function,
                                                                     Record.Descriptor->ParameterTypes,
                                                                     Record.Descriptor->ReturnType,
                                                                     Record.Descriptor->Multicast,
                                                                     Record.Descriptor->ThreadSafe);
                if (!Record.Descriptor->Bind(Record.State.get(), Callback))
                    throw Error("DISPOSED_OBJECT", "Delegate is no longer alive");
                return Undefined(Env);
            });
        }

        napi_value DelegateUnbind(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                MethodArguments Args;
                ReadMethodArguments(Env, Info, Args);
                auto& Record = GetDelegateRecord(Env, Args.This);
                RequireAlive(Record);
                if (Record.Descriptor->Multicast)
                    throw Error("INVALID_VALUE", "Delegate.unbind requires a single-cast delegate");
                Record.Descriptor->Unbind(Record.State.get());
                return Undefined(Env);
            });
        }

        napi_value DelegateIsBound(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                napi_value This = GetThis(Env, Info);
                auto& Record = GetDelegateRecord(Env, This);
                bool bBound = Record.Descriptor && Record.State &&
                              Record.Descriptor->IsAlive(Record.State.get()) &&
                              Record.Descriptor->IsBound(Record.State.get());
                napi_value Result = nullptr;
                Check(napi_get_boolean(Env, bBound, &Result), "napi_get_boolean delegate bound");
                return Result;
            });
        }

        napi_value DelegateExecute(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                MethodArguments Args;
                ReadMethodArguments(Env, Info, Args);
                auto& Record = GetDelegateRecord(Env, Args.This);
                RequireAlive(Record);
                if (Record.Descriptor->Multicast)
                    throw Error("INVALID_VALUE", "Delegate.execute requires a single-cast delegate");
                if (!Record.Descriptor->IsBound(Record.State.get()))
                    throw Error("INVALID_VALUE", "Delegate is not bound");
                auto Converted = ConvertArguments(Env, *Record.Owner,
                                                  std::span<const std::type_index>(Record.Descriptor->ParameterTypes),
                                                  Args.Count, Args.Values,
                                                  std::span<const std::string>(Record.Descriptor->ParameterNames));
                auto BorrowGuards = Converted.EnterBorrows(Env);
                std::any Result = Record.Descriptor->Invoke(Record.State.get(), Converted.View());
                return ToJS(Env, *Record.Owner, Result);
            });
        }

        napi_value DelegateExecuteIfBound(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                MethodArguments Args;
                ReadMethodArguments(Env, Info, Args);
                auto& Record = GetDelegateRecord(Env, Args.This);
                RequireAlive(Record);
                if (Record.Descriptor->Multicast)
                    throw Error("INVALID_VALUE", "Delegate.executeIfBound requires a single-cast delegate");
                if (!Record.Descriptor->IsBound(Record.State.get()))
                    return Undefined(Env);
                auto Converted = ConvertArguments(Env, *Record.Owner,
                                                  std::span<const std::type_index>(Record.Descriptor->ParameterTypes),
                                                  Args.Count, Args.Values,
                                                  std::span<const std::string>(Record.Descriptor->ParameterNames));
                auto BorrowGuards = Converted.EnterBorrows(Env);
                std::any Result = Record.Descriptor->Invoke(Record.State.get(), Converted.View());
                if (Record.Descriptor->ReturnType == typeid(void))
                {
                    napi_value True = nullptr;
                    Check(napi_get_boolean(Env, true, &True), "napi_get_boolean delegate executed");
                    return True;
                }
                return ToJS(Env, *Record.Owner, Result);
            });
        }

        napi_value MulticastAdd(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                MethodArguments Args;
                ReadMethodArguments(Env, Info, Args);
                auto& Record = GetDelegateRecord(Env, Args.This);
                RequireAlive(Record);
                if (!Record.Descriptor->Multicast)
                    throw Error("INVALID_VALUE", "MulticastDelegate.add requires a multicast delegate");
                napi_value Function = RequireFunction(Env, Args, 0);
                auto Callback = std::make_shared<JsDelegateCallback>(Env, Record.Owner, Function,
                                                                     Record.Descriptor->ParameterTypes,
                                                                     Record.Descriptor->ReturnType,
                                                                     Record.Descriptor->Multicast,
                                                                     Record.Descriptor->ThreadSafe);
                FDelegateHandle Handle = Record.Descriptor->Add(Record.State.get(), Callback);
                if (!Handle.IsValid())
                    throw Error("DISPOSED_OBJECT", "Delegate is no longer alive");
                return WrapDelegateHandle(Env, *Record.Owner, Record.State, *Record.Descriptor, Handle);
            });
        }

        napi_value MulticastRemove(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                MethodArguments Args;
                ReadMethodArguments(Env, Info, Args);
                auto& Record = GetDelegateRecord(Env, Args.This);
                if (!Record.Descriptor || !Record.State)
                    return Undefined(Env);
                if (Args.Count < 1)
                    throw Error("INVALID_VALUE", "MulticastDelegate.remove requires a DelegateHandle");
                DelegateHandleRecord* HandleRecord = KindOf(Env, Args.Values[0]) == napi_object
                    ? UnwrapTyped<DelegateHandleRecord>(Env, Args.Values[0]) : nullptr;
                if (!HandleRecord)
                    throw Error("INVALID_VALUE", "MulticastDelegate.remove expects a DelegateHandle");
                bool bRemoved = false;
                if (!HandleRecord->Disposed && HandleRecord->Descriptor == Record.Descriptor &&
                    HandleRecord->State == Record.State && Record.Descriptor->IsAlive(Record.State.get()))
                {
                    bRemoved = Record.Descriptor->Remove(Record.State.get(), HandleRecord->Handle);
                    if (bRemoved)
                        HandleRecord->Disposed = true;
                }
                napi_value Result = nullptr;
                Check(napi_get_boolean(Env, bRemoved, &Result), "napi_get_boolean delegate remove");
                return Result;
            });
        }

        napi_value MulticastClear(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                MethodArguments Args;
                ReadMethodArguments(Env, Info, Args);
                auto& Record = GetDelegateRecord(Env, Args.This);
                RequireAlive(Record);
                if (!Record.Descriptor->Multicast || Record.Descriptor->EventOnly || Record.EventOnly)
                    throw Error("INVALID_VALUE", "clear is only available on MulticastDelegate");
                Record.Descriptor->Clear(Record.State.get());
                return Undefined(Env);
            });
        }

        napi_value MulticastIsBound(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                napi_value This = GetThis(Env, Info);
                auto& Record = GetDelegateRecord(Env, This);
                bool bBound = Record.Descriptor && Record.State &&
                              Record.Descriptor->IsAlive(Record.State.get()) &&
                              Record.Descriptor->IsBound(Record.State.get());
                napi_value Result = nullptr;
                Check(napi_get_boolean(Env, bBound, &Result), "napi_get_boolean multicast bound");
                return Result;
            });
        }

        napi_value MulticastBroadcast(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                MethodArguments Args;
                ReadMethodArguments(Env, Info, Args);
                auto& Record = GetDelegateRecord(Env, Args.This);
                RequireAlive(Record);
                if (!Record.Descriptor->Multicast || Record.Descriptor->EventOnly || Record.EventOnly)
                    throw Error("INVALID_VALUE", "broadcast is only available on MulticastDelegate");
                auto Converted = ConvertArguments(Env, *Record.Owner,
                                                  std::span<const std::type_index>(Record.Descriptor->ParameterTypes),
                                                  Args.Count, Args.Values,
                                                  std::span<const std::string>(Record.Descriptor->ParameterNames));
                auto BorrowGuards = Converted.EnterBorrows(Env);
                Record.Descriptor->Broadcast(Record.State.get(), Converted.View());
                return Undefined(Env);
            });
        }

        napi_value DelegateHandleIsValid(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                napi_value This = GetThis(Env, Info);
                auto& Record = GetDelegateHandleRecord(Env, This);
                bool bValid = !Record.Disposed && Record.Descriptor && Record.State &&
                              Record.Descriptor->IsAlive(Record.State.get()) && Record.Handle.IsValid();
                napi_value Result = nullptr;
                Check(napi_get_boolean(Env, bValid, &Result), "napi_get_boolean delegate handle valid");
                return Result;
            });
        }

        napi_value DelegateHandleDispose(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                napi_value This = GetThis(Env, Info);
                auto& Record = GetDelegateHandleRecord(Env, This);
                if (!Record.Disposed)
                {
                    if (Record.Descriptor && Record.State &&
                        Record.Descriptor->IsAlive(Record.State.get()))
                        Record.Descriptor->Remove(Record.State.get(), Record.Handle);
                    Record.Disposed = true;
                }
                return Undefined(Env);
            });
        }

        void DefineDelegateClass(napi_env Env, napi_value* Exports, const char* Name,
                                 napi_callback ConstructorCallback,
                                 const napi_property_descriptor* Properties, std::size_t PropertyCount,
                                 napi_ref* OutReference)
        {
            napi_value Constructor = nullptr;
            Check(napi_create_function(Env, Name, NAPI_AUTO_LENGTH, ConstructorCallback, nullptr, &Constructor),
                  "napi_create_function delegate constructor");
            napi_value Prototype = nullptr;
            Check(napi_create_object(Env, &Prototype), "napi_create_object delegate prototype");
            SetProperty(Env, Prototype, "constructor", Constructor);
            Check(napi_define_properties(Env, Prototype, PropertyCount, Properties),
                  "napi_define_properties delegate");
            SetProperty(Env, Constructor, "prototype", Prototype);
            Check(napi_create_reference(Env, Constructor, 1, OutReference),
                  "napi_create_reference delegate constructor");
            SetExport(Env, *Exports, Name, Constructor);
        }
    }

    napi_value WrapDelegate(napi_env Env, Runtime& Runtime, const NativeDelegate& Native)
    {
        if (!Native.State)
            throw Error("INTERNAL_ERROR", "Delegate has no state");
        const DelegateDescriptor* Descriptor = Runtime.Types().FindDelegate(Native.Type);
        if (!Descriptor)
            throw Error("INTERNAL_ERROR", "Missing delegate descriptor");
        const bool bEventOnly = Descriptor->EventOnly || Native.EventOnly;
        napi_ref ConstructorRef = Descriptor->Multicast
            ? (bEventOnly ? Runtime.EventDelegateConstructor : Runtime.MulticastDelegateConstructor)
            : Runtime.DelegateConstructor;
        if (!ConstructorRef)
            throw Error("INTERNAL_ERROR", "Missing delegate constructor");
        napi_value Object = nullptr;
        Check(napi_create_object(Env, &Object), "napi_create_object delegate");
        napi_value Constructor = nullptr;
        Check(napi_get_reference_value(Env, ConstructorRef, &Constructor),
              "napi_get_reference_value delegate constructor");
        napi_value Prototype = GetProperty(Env, Constructor, "prototype");
        SetProperty(Env, Object, "__proto__", Prototype);
        auto* Record = new DelegateRecord(Runtime.shared_from_this(), Native.State, Descriptor, bEventOnly);
        WrapTyped(Env, Object, Record, FinalizeDelegate, "napi_wrap delegate");
        return Object;
    }

    napi_value WrapDelegateHandle(napi_env Env, Runtime& Runtime, const std::shared_ptr<void>& State,
                                  const DelegateDescriptor& Descriptor, FDelegateHandle Handle)
    {
        if (!Runtime.DelegateHandleConstructor)
            throw Error("INTERNAL_ERROR", "Missing DelegateHandle constructor");
        napi_value Object = nullptr;
        Check(napi_create_object(Env, &Object), "napi_create_object delegate handle");
        napi_value Constructor = nullptr;
        Check(napi_get_reference_value(Env, Runtime.DelegateHandleConstructor, &Constructor),
              "napi_get_reference_value delegate handle constructor");
        napi_value Prototype = GetProperty(Env, Constructor, "prototype");
        SetProperty(Env, Object, "__proto__", Prototype);
        auto* Record = new DelegateHandleRecord(Runtime.shared_from_this(), State, &Descriptor, Handle, false);
        WrapTyped(Env, Object, Record, FinalizeDelegateHandle, "napi_wrap delegate handle");
        return Object;
    }

    std::any ToNativeDelegate(napi_env Env, Runtime& Runtime, napi_value Value, const DelegateDescriptor& Descriptor)
    {
        napi_valuetype Kind = KindOf(Env, Value);
        if (Kind == napi_function)
        {
            std::shared_ptr<void> State = Descriptor.CreateState();
            if (!State)
                throw Error("INTERNAL_ERROR", "Delegate descriptor cannot create state");
            auto Callback = std::make_shared<JsDelegateCallback>(Env, Runtime.shared_from_this(), Value,
                                                                 Descriptor.ParameterTypes, Descriptor.ReturnType,
                                                                 Descriptor.Multicast, Descriptor.ThreadSafe);
            if (Descriptor.Multicast)
            {
                if (!Descriptor.Add(State.get(), Callback).IsValid())
                    throw Error("DISPOSED_OBJECT", "Delegate is not alive");
            }
            else if (!Descriptor.Bind(State.get(), Callback))
            {
                throw Error("DISPOSED_OBJECT", "Delegate is not alive");
            }
            return Descriptor.MakeNative(State);
        }
        if (Kind == napi_object)
        {
            DelegateRecord* Record = UnwrapTyped<DelegateRecord>(Env, Value);
            if (Record && Record->Descriptor && Record->Descriptor->NativeType == Descriptor.NativeType)
            {
                return Descriptor.MakeNative(Record->State);
            }
        }
        throw Error("INVALID_VALUE", "Delegate argument must be a function or delegate object");
    }

    void ExportDelegateClasses(napi_env Env, napi_value* Exports, const std::shared_ptr<Runtime>& Runtime)
    {
        const napi_property_descriptor DelegateProperties[] = {
            {"bind", nullptr, DelegateBind, nullptr, nullptr, nullptr, napi_default, nullptr},
            {"unbind", nullptr, DelegateUnbind, nullptr, nullptr, nullptr, napi_default, nullptr},
            {"execute", nullptr, DelegateExecute, nullptr, nullptr, nullptr, napi_default, nullptr},
            {"executeIfBound", nullptr, DelegateExecuteIfBound, nullptr, nullptr, nullptr, napi_default, nullptr},
            {"isBound", nullptr, nullptr, DelegateIsBound, nullptr, nullptr, napi_default, nullptr},
        };
        const napi_property_descriptor MulticastProperties[] = {
            {"add", nullptr, MulticastAdd, nullptr, nullptr, nullptr, napi_default, nullptr},
            {"remove", nullptr, MulticastRemove, nullptr, nullptr, nullptr, napi_default, nullptr},
            {"clear", nullptr, MulticastClear, nullptr, nullptr, nullptr, napi_default, nullptr},
            {"broadcast", nullptr, MulticastBroadcast, nullptr, nullptr, nullptr, napi_default, nullptr},
            {"isBound", nullptr, nullptr, MulticastIsBound, nullptr, nullptr, napi_default, nullptr},
        };
        const napi_property_descriptor EventProperties[] = {
            {"add", nullptr, MulticastAdd, nullptr, nullptr, nullptr, napi_default, nullptr},
            {"remove", nullptr, MulticastRemove, nullptr, nullptr, nullptr, napi_default, nullptr},
            {"isBound", nullptr, nullptr, MulticastIsBound, nullptr, nullptr, napi_default, nullptr},
        };
        napi_property_descriptor HandleProperties[3] = {
            {"dispose", nullptr, DelegateHandleDispose, nullptr, nullptr, nullptr, napi_default, nullptr},
            {"isValid", nullptr, nullptr, DelegateHandleIsValid, nullptr, nullptr, napi_default, nullptr},
            {nullptr, nullptr, DelegateHandleDispose, nullptr, nullptr, nullptr, napi_default, nullptr},
        };
        std::size_t HandlePropertyCount = 2;
        napi_value Global = nullptr;
        if (napi_get_global(Env, &Global) == napi_ok)
        {
            napi_value Symbol = GetProperty(Env, Global, "Symbol");
            if (KindOf(Env, Symbol) == napi_function || KindOf(Env, Symbol) == napi_object)
            {
                napi_value DisposeSymbol = GetProperty(Env, Symbol, "dispose");
                if (KindOf(Env, DisposeSymbol) != napi_undefined)
                {
                    HandleProperties[2].name = DisposeSymbol;
                    HandlePropertyCount = 3;
                }
            }
        }
        DefineDelegateClass(Env, Exports, "Delegate", DelegateConstructor, DelegateProperties,
                            std::size(DelegateProperties), &Runtime->DelegateConstructor);
        DefineDelegateClass(Env, Exports, "MulticastDelegate", DelegateConstructor, MulticastProperties,
                            std::size(MulticastProperties), &Runtime->MulticastDelegateConstructor);
        DefineDelegateClass(Env, Exports, "EventDelegate", DelegateConstructor, EventProperties,
                            std::size(EventProperties), &Runtime->EventDelegateConstructor);
        DefineDelegateClass(Env, Exports, "DelegateHandle", DelegateHandleConstructor, HandleProperties,
                            HandlePropertyCount, &Runtime->DelegateHandleConstructor);
    }
}
