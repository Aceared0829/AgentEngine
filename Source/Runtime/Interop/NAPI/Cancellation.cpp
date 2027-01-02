#include "Internal.h"

#include <utility>
#include <vector>

namespace AgentEngine::Interop
{
    void CancelBridgedAsync(void* ScriptEnv) noexcept
    {
        Detail::CancelTrackedCancellationSources(static_cast<napi_env>(ScriptEnv));
    }
}

namespace AgentEngine::Interop::Detail
{
    void TrackCancellationSource(napi_env Env, const std::shared_ptr<AgentEngine::FCancellationSource>& Source);
    void CancelTrackedCancellationSources(napi_env Env) noexcept;

    namespace
    {
        using AbortThunk = CancellationBridge::AbortThunk;

        struct SourceList
        {
            std::mutex Mutex;
            struct Item
            {
                napi_env Env = nullptr;
                std::weak_ptr<AgentEngine::FCancellationSource> Source;
            };
            std::vector<Item> Items;
        };

        SourceList& TrackedSources()
        {
            static SourceList List;
            return List;
        }

        napi_value OnAbort(napi_env Env, napi_callback_info Info)
        {
            void* Data = nullptr;
            napi_get_cb_info(Env, Info, nullptr, nullptr, nullptr, &Data);
            if (Data)
            {
                auto* Holder = static_cast<std::shared_ptr<AbortThunk>*>(Data);
                if (Holder && *Holder && (*Holder)->Source)
                    (*Holder)->Source->Cancel();
            }
            napi_value Result = nullptr;
            napi_get_undefined(Env, &Result);
            return Result;
        }

        void FinalizeAbortThunk(napi_env, void* Data, void*)
        {
            delete static_cast<std::shared_ptr<AbortThunk>*>(Data);
        }

        void ClearPending(napi_env Env)
        {
            bool bPending = false;
            if (Env && napi_is_exception_pending(Env, &bPending) == napi_ok && bPending)
            {
                napi_value Exception = nullptr;
                napi_get_and_clear_last_exception(Env, &Exception);
            }
        }

        struct FAbortSignalParts
        {
            napi_value Aborted = nullptr;
            napi_value Add = nullptr;
            napi_value Remove = nullptr;
        };

        bool ReadAbortSignal(napi_env Env, napi_value Value, FAbortSignalParts& Parts)
        {
            if (KindOf(Env, Value) != napi_object || IsNull(Env, Value))
                return false;
            Parts.Aborted = GetProperty(Env, Value, "aborted");
            Parts.Add = GetProperty(Env, Value, "addEventListener");
            Parts.Remove = GetProperty(Env, Value, "removeEventListener");
            return KindOf(Env, Parts.Aborted) == napi_boolean && KindOf(Env, Parts.Add) == napi_function &&
                   KindOf(Env, Parts.Remove) == napi_function;
        }

        napi_value WrapCancellationToken(napi_env Env, const std::shared_ptr<Runtime>& Runtime,
                                         napi_value Constructor, AgentEngine::FCancellationToken Token)
        {
            napi_value Object = nullptr;
            Check(napi_create_object(Env, &Object), "napi_create_object cancellation token");
            if (Constructor)
            {
                napi_value Prototype = GetProperty(Env, Constructor, "prototype");
                SetProperty(Env, Object, "__proto__", Prototype);
            }
            auto Record = std::make_unique<CancellationTokenRecord>(Runtime, std::move(Token));
            Check(napi_wrap(Env, Object, static_cast<WrapperHeader*>(Record.get()),
                            [](napi_env, void* Data, void*) {
                DeleteTyped<CancellationTokenRecord>(Data);
            }, nullptr, nullptr), "napi_wrap cancellation token");
            Record.release();
            Check(napi_type_tag_object(Env, Object, &CancellationTokenRecord::TypeTag),
                  "napi_type_tag_object cancellation token");
            return Object;
        }

        napi_value CancellationTokenConstruct(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                throw Error("INVALID_VALUE", "CancellationToken cannot be constructed directly");
            });
        }

        napi_value CancellationTokenCancelled(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                napi_value This = GetThis(Env, Info);
                auto* Record = UnwrapTyped<CancellationTokenRecord>(Env, This);
                if (!Record)
                    throw Error("INVALID_VALUE", "Invalid CancellationToken");
                napi_value Result = nullptr;
                Check(napi_get_boolean(Env, Record->Token.IsCancelled(), &Result),
                      "napi_get_boolean cancellation token");
                return Result;
            });
        }

        napi_value CancellationSourceConstruct(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                CallbackArgs Args;
                ReadCallbackArgs(Env, Info, Args);
                if (!Args.Data || !Args.Data->Owner)
                    throw Error("INTERNAL_ERROR", "Missing cancellation runtime");
                napi_value NewTarget = nullptr;
                Check(napi_get_new_target(Env, Info, &NewTarget), "napi_get_new_target cancellation source");
                if (!NewTarget || IsUndefined(Env, NewTarget))
                    throw Error("INVALID_VALUE", "CancellationSource must be constructed with new");
                napi_value This = Args.This ? Args.This : GetThis(Env, Info);
                auto Source = std::make_shared<AgentEngine::FCancellationSource>();
                TrackCancellationSource(Env, Source);
                auto Record = std::make_unique<CancellationSourceRecord>(Args.Data->Owner, Source, Source->Token());
                Check(napi_wrap(Env, This, static_cast<WrapperHeader*>(Record.get()),
                                [](napi_env, void* Data, void*) {
                    auto* SourceRecord = static_cast<CancellationSourceRecord*>(
                        static_cast<WrapperHeader*>(Data));
                    if (SourceRecord && SourceRecord->Magic == WrapperHeader::MagicValue &&
                        SourceRecord->Kind == CancellationSourceRecord::KindTag)
                    {
                        SourceRecord->Source.reset();
                    }
                    DeleteTyped<CancellationSourceRecord>(Data);
                }, nullptr, nullptr), "napi_wrap cancellation source");
                Record.release();
                Check(napi_type_tag_object(Env, This, &CancellationSourceRecord::TypeTag),
                      "napi_type_tag_object cancellation source");
                return This;
            });
        }

        CancellationSourceRecord& SourceFromThis(napi_env Env, napi_callback_info Info)
        {
            napi_value This = GetThis(Env, Info);
            auto* Record = UnwrapTyped<CancellationSourceRecord>(Env, This);
            if (!Record)
                throw Error("INVALID_VALUE", "Invalid CancellationSource");
            return *Record;
        }

        napi_value CancellationSourceToken(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                auto& Record = SourceFromThis(Env, Info);
                napi_ref Constructor = nullptr;
                if (Record.Owner && Record.Owner->Hub)
                {
                    std::lock_guard Lock(Record.Owner->Hub->Mutex);
                    if (auto It = Record.Owner->Hub->CancellationBindings.find(Env);
                        It != Record.Owner->Hub->CancellationBindings.end())
                        Constructor = It->second.Token;
                }
                napi_value ConstructorValue = nullptr;
                if (Constructor)
                    Check(napi_get_reference_value(Env, Constructor, &ConstructorValue),
                          "napi_get_reference_value cancellation token");
                return WrapCancellationToken(Env, Record.Owner, ConstructorValue, Record.Token);
            });
        }

        napi_value CancellationSourceCancel(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                auto& Record = SourceFromThis(Env, Info);
                if (Record.Source)
                    Record.Source->Cancel();
                return Undefined(Env);
            });
        }

        napi_value CancellationSourceCancelled(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                auto& Record = SourceFromThis(Env, Info);
                napi_value Result = nullptr;
                Check(napi_get_boolean(Env, Record.Token.IsCancelled(), &Result),
                      "napi_get_boolean cancellation source");
                return Result;
            });
        }

        napi_value CancellationSourceDispose(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                auto& Record = SourceFromThis(Env, Info);
                if (!Record.Disposed)
                {
                    Record.Disposed = true;
                    Record.Source.reset();
                }
                return Undefined(Env);
            });
        }

        void DefineDisposeSymbol(napi_env Env, napi_value Prototype, napi_callback Callback)
        {
            napi_value Global = nullptr;
            if (napi_get_global(Env, &Global) != napi_ok)
                return;
            napi_value Symbol = GetProperty(Env, Global, "Symbol");
            if (KindOf(Env, Symbol) != napi_object && KindOf(Env, Symbol) != napi_function)
                return;
            napi_value DisposeSymbol = GetProperty(Env, Symbol, "dispose");
            if (IsUndefined(Env, DisposeSymbol))
                return;
            napi_property_descriptor Descriptor{nullptr, DisposeSymbol, Callback, nullptr, nullptr,
                                                nullptr, napi_default, nullptr};
            Check(napi_define_properties(Env, Prototype, 1, &Descriptor),
                  "napi_define_properties Symbol.dispose cancellation");
        }

        napi_value DefineConstructor(napi_env Env, const char* Name, napi_callback Constructor,
                                     const napi_property_descriptor* Properties, std::size_t Count,
                                     void* Data)
        {
            napi_value Function = nullptr;
            Check(napi_create_function(Env, Name, NAPI_AUTO_LENGTH, Constructor, Data, &Function),
                  "napi_create_function cancellation");
            napi_value Prototype = nullptr;
            Check(napi_create_object(Env, &Prototype), "napi_create_object cancellation prototype");
            SetProperty(Env, Prototype, "constructor", Function);
            if (Count > 0)
                Check(napi_define_properties(Env, Prototype, Count, Properties),
                      "napi_define_properties cancellation");
            SetProperty(Env, Function, "prototype", Prototype);
            return Function;
        }

        constexpr std::string_view NamespaceMarker = "__agentengine_namespace__";

        bool IsNamespaceObject(napi_env Env, napi_value Object)
        {
            if (!IsPlainObject(Env, Object) || !HasOwn(Env, Object, NamespaceMarker))
                return false;
            napi_value Marker = GetProperty(Env, Object, NamespaceMarker);
            bool bMarker = false;
            return KindOf(Env, Marker) == napi_boolean &&
                   napi_get_value_bool(Env, Marker, &bMarker) == napi_ok && bMarker;
        }

        void AttachConstructors(napi_env Env, napi_value Object, napi_value Token, napi_value Source)
        {
            if (!Object || IsNull(Env, Object) || IsUndefined(Env, Object))
                return;
            if (!HasOwn(Env, Object, "CancellationToken"))
                SetProperty(Env, Object, "CancellationToken", Token);
            if (!HasOwn(Env, Object, "CancellationSource"))
                SetProperty(Env, Object, "CancellationSource", Source);
        }

        void AttachToNamespaces(napi_env Env, napi_value Object, napi_value Token, napi_value Source)
        {
            for (const auto& Key : OwnKeys(Env, Object))
            {
                napi_value Child = GetProperty(Env, Object, Key);
                if (!IsNamespaceObject(Env, Child))
                    continue;
                AttachConstructors(Env, Child, Token, Source);
                AttachToNamespaces(Env, Child, Token, Source);
            }
        }

        AgentEngine::FCancellationToken BridgeAbortSignal(napi_env Env, Runtime& Runtime, napi_value Value,
                                                          const FAbortSignalParts& Parts)
        {
            if (!CurrentCancellationBridges)
                throw Error("INVALID_VALUE", "AbortSignal can only be bridged as a call argument");
            auto Source = std::make_shared<AgentEngine::FCancellationSource>();
            TrackCancellationSource(Env, Source);
            bool bAborted = false;
            Check(napi_get_value_bool(Env, Parts.Aborted, &bAborted), "napi_get_value_bool abort signal");
            if (bAborted)
            {
                Source->Cancel();
                return Source->Token();
            }

            auto Thunk = std::make_shared<AbortThunk>();
            Thunk->Source = Source;
            auto Holder = std::make_unique<std::shared_ptr<AbortThunk>>(Thunk);
            napi_value Listener = nullptr;
            Check(napi_create_function(Env, "abort", NAPI_AUTO_LENGTH, OnAbort, Holder.get(), &Listener),
                  "napi_create_function abort listener");
            Check(napi_add_finalizer(Env, Listener, Holder.get(), FinalizeAbortThunk, nullptr, nullptr),
                  "napi_add_finalizer abort listener");
            Holder.release();
            napi_value Type = String(Env, "abort");
            napi_value CallArgs[2] = {Type, Listener};
            napi_value Result = nullptr;
            napi_status Status = napi_call_function(Env, Value, Parts.Add, 2, CallArgs, &Result);
            if (Status != napi_ok || HasPendingException(Env))
            {
                ClearPending(Env);
                Source->Cancel();
                throw Error("INVALID_VALUE", "AbortSignal addEventListener failed");
            }

            CancellationBridge Bridge;
            Bridge.Owner = Runtime.shared_from_this();
            Bridge.Source = Source;
            Bridge.Env = Env;
            Bridge.Thunk = std::move(Thunk);
            Check(napi_create_reference(Env, Value, 1, &Bridge.Signal), "napi_create_reference abort signal");
            Check(napi_create_reference(Env, Listener, 1, &Bridge.Listener),
                  "napi_create_reference abort listener");
            auto Token = Source->Token();
            CurrentCancellationBridges->push_back(std::move(Bridge));
            return Token;
        }
    }

    thread_local std::vector<CancellationBridge>* CurrentCancellationBridges = nullptr;

    void TrackCancellationSource(napi_env Env, const std::shared_ptr<AgentEngine::FCancellationSource>& Source)
    {
        if (!Env || !Source)
            return;
        auto& List = TrackedSources();
        std::lock_guard Lock(List.Mutex);
        if (List.Items.size() > 256)
        {
            std::vector<SourceList::Item> Kept;
            Kept.reserve(List.Items.size());
            for (auto& Item : List.Items)
            {
                if (!Item.Source.expired())
                    Kept.push_back(std::move(Item));
            }
            List.Items.swap(Kept);
        }
        List.Items.push_back(SourceList::Item{Env, Source});
    }

    void CancelTrackedCancellationSources(napi_env Env) noexcept
    {
        std::vector<std::shared_ptr<AgentEngine::FCancellationSource>> Live;
        {
            auto& List = TrackedSources();
            std::lock_guard Lock(List.Mutex);
            std::vector<SourceList::Item> Kept;
            Kept.reserve(List.Items.size());
            for (auto& Item : List.Items)
            {
                auto Source = Item.Source.lock();
                if (!Source)
                    continue;
                Kept.push_back(SourceList::Item{Item.Env, Source});
                if (!Env || Item.Env == Env)
                    Live.push_back(Source);
            }
            List.Items.swap(Kept);
        }
        for (auto& Source : Live)
        {
            try
            {
                Source->Cancel();
            }
            catch (...)
            {
            }
        }
    }

    CancellationBridge::~CancellationBridge()
    {
        Release();
    }

    CancellationBridge::CancellationBridge(CancellationBridge&& Other) noexcept
        : Owner(std::move(Other.Owner)), Source(std::move(Other.Source)), Env(Other.Env),
          Signal(Other.Signal), Listener(Other.Listener), Thunk(std::move(Other.Thunk)),
          Released(Other.Released)
    {
        Other.Env = nullptr;
        Other.Signal = nullptr;
        Other.Listener = nullptr;
        Other.Released = true;
    }

    CancellationBridge& CancellationBridge::operator=(CancellationBridge&& Other) noexcept
    {
        if (this == &Other)
            return *this;
        Release();
        Owner = std::move(Other.Owner);
        Source = std::move(Other.Source);
        Env = Other.Env;
        Signal = Other.Signal;
        Listener = Other.Listener;
        Thunk = std::move(Other.Thunk);
        Released = Other.Released;
        Other.Env = nullptr;
        Other.Signal = nullptr;
        Other.Listener = nullptr;
        Other.Released = true;
        return *this;
    }

    void CancellationBridge::Release(bool bInvokeJs) noexcept
    {
        if (Released)
            return;
        Released = true;
        auto OwnerCopy = std::move(Owner);
        auto SourceCopy = std::move(Source);
        auto ThunkCopy = std::move(Thunk);
        napi_env EnvCopy = Env;
        napi_ref SignalCopy = Signal;
        napi_ref ListenerCopy = Listener;
        Env = nullptr;
        Signal = nullptr;
        Listener = nullptr;
        const bool bAlive = OwnerCopy && EnvCopy &&
                            OwnerCopy->EnvAlive.load(std::memory_order_acquire);
        if (bAlive && bInvokeJs)
        {
            bool bPending = false;
            napi_value Pending = nullptr;
            const bool bHadPending = napi_is_exception_pending(EnvCopy, &bPending) == napi_ok && bPending &&
                napi_get_and_clear_last_exception(EnvCopy, &Pending) == napi_ok;
            if (SignalCopy && ListenerCopy)
            {
                napi_handle_scope Scope = nullptr;
                const bool bScope = napi_open_handle_scope(EnvCopy, &Scope) == napi_ok;
                napi_value SignalValue = nullptr;
                napi_value ListenerValue = nullptr;
                if (napi_get_reference_value(EnvCopy, SignalCopy, &SignalValue) == napi_ok && SignalValue &&
                    napi_get_reference_value(EnvCopy, ListenerCopy, &ListenerValue) == napi_ok && ListenerValue)
                {
                    napi_value Remove = nullptr;
                    napi_value Type = nullptr;
                    if (napi_get_named_property(EnvCopy, SignalValue, "removeEventListener", &Remove) == napi_ok &&
                        Remove && napi_create_string_utf8(EnvCopy, "abort", NAPI_AUTO_LENGTH, &Type) == napi_ok)
                    {
                        napi_value CallArgs[2] = {Type, ListenerValue};
                        napi_value Result = nullptr;
                        napi_call_function(EnvCopy, SignalValue, Remove, 2, CallArgs, &Result);
                    }
                }
                ClearPending(EnvCopy);
                if (bScope)
                    napi_close_handle_scope(EnvCopy, Scope);
            }
            ClearPending(EnvCopy);
            if (bHadPending)
                napi_throw(EnvCopy, Pending);
        }
        if (bAlive && SignalCopy)
            napi_delete_reference(EnvCopy, SignalCopy);
        if (bAlive && ListenerCopy)
            napi_delete_reference(EnvCopy, ListenerCopy);
        if (ThunkCopy)
            ThunkCopy->Source.reset();
        SourceCopy.reset();
    }

    std::any ConvertCancellationArgument(napi_env Env, Runtime& Runtime, napi_value Value)
    {
        if (!Value || IsUndefined(Env, Value) || IsNull(Env, Value))
            return AgentEngine::FCancellationToken{};
        if (KindOf(Env, Value) == napi_object && !IsNull(Env, Value))
        {
            if (auto* Token = UnwrapTyped<CancellationTokenRecord>(Env, Value))
                return Token->Token;
            FAbortSignalParts Parts;
            if (ReadAbortSignal(Env, Value, Parts))
                return BridgeAbortSignal(Env, Runtime, Value, Parts);
        }
        throw Error("INVALID_VALUE",
                    "Expected a CancellationToken or an AbortSignal with aborted and abort listeners");
    }

    void ReleaseCancellationConstructors(EnvTypeHub& Hub, napi_env Env) noexcept
    {
        EnvTypeHub::CancellationConstructors Bindings;
        {
            std::lock_guard Lock(Hub.Mutex);
            auto It = Hub.CancellationBindings.find(Env);
            if (It == Hub.CancellationBindings.end())
                return;
            Bindings = It->second;
            Hub.CancellationBindings.erase(It);
        }
        if (!Env)
            return;
        if (Bindings.Token)
            napi_delete_reference(Env, Bindings.Token);
        if (Bindings.Source)
            napi_delete_reference(Env, Bindings.Source);
        delete Bindings.CallbackData;
    }

    void ExportCancellationTypes(napi_env Env, napi_value* Exports, const std::shared_ptr<Runtime>& Runtime)
    {
        if (!Env || !Exports || !Runtime || !Runtime->Hub)
            return;
        napi_ref TokenRef = nullptr;
        napi_ref SourceRef = nullptr;
        {
            std::lock_guard Lock(Runtime->Hub->Mutex);
            if (auto It = Runtime->Hub->CancellationBindings.find(Env);
                It != Runtime->Hub->CancellationBindings.end())
            {
                TokenRef = It->second.Token;
                SourceRef = It->second.Source;
            }
        }
        if (!TokenRef || !SourceRef)
        {
            auto* Data = new ExternalData(Runtime);
            const napi_property_descriptor TokenProperties[] = {
                {"cancelled", nullptr, nullptr, CancellationTokenCancelled, nullptr, nullptr, napi_default, nullptr},
            };
            napi_value TokenConstructor = DefineConstructor(
                Env, "CancellationToken", CancellationTokenConstruct, TokenProperties,
                std::size(TokenProperties), Data);
            const napi_property_descriptor SourceProperties[] = {
                {"token", nullptr, nullptr, CancellationSourceToken, nullptr, nullptr, napi_default, nullptr},
                {"cancelled", nullptr, nullptr, CancellationSourceCancelled, nullptr, nullptr, napi_default, nullptr},
                {"cancel", nullptr, CancellationSourceCancel, nullptr, nullptr, nullptr, napi_default, nullptr},
                {"dispose", nullptr, CancellationSourceDispose, nullptr, nullptr, nullptr, napi_default, nullptr},
            };
            napi_value SourceConstructor = DefineConstructor(
                Env, "CancellationSource", CancellationSourceConstruct, SourceProperties,
                std::size(SourceProperties), Data);
            napi_value SourcePrototype = GetProperty(Env, SourceConstructor, "prototype");
            DefineDisposeSymbol(Env, SourcePrototype, CancellationSourceDispose);
            Check(napi_create_reference(Env, TokenConstructor, 1, &TokenRef),
                  "napi_create_reference cancellation token");
            Check(napi_create_reference(Env, SourceConstructor, 1, &SourceRef),
                  "napi_create_reference cancellation source");
            std::lock_guard Lock(Runtime->Hub->Mutex);
            auto& Slot = Runtime->Hub->CancellationBindings[Env];
            if (Slot.Token || Slot.Source)
            {
                napi_delete_reference(Env, TokenRef);
                napi_delete_reference(Env, SourceRef);
                delete Data;
                TokenRef = Slot.Token;
                SourceRef = Slot.Source;
            }
            else
            {
                Slot.Token = TokenRef;
                Slot.Source = SourceRef;
                Slot.CallbackData = Data;
            }
        }
        napi_value TokenValue = nullptr;
        napi_value SourceValue = nullptr;
        Check(napi_get_reference_value(Env, TokenRef, &TokenValue),
              "napi_get_reference_value cancellation token");
        Check(napi_get_reference_value(Env, SourceRef, &SourceValue),
              "napi_get_reference_value cancellation source");
        if (!TokenValue || !SourceValue)
            throw std::runtime_error("Missing shared cancellation constructors");
        SetExport(Env, *Exports, "CancellationToken", TokenValue);
        SetExport(Env, *Exports, "CancellationSource", SourceValue);
        AttachToNamespaces(Env, *Exports, TokenValue, SourceValue);
    }
}
