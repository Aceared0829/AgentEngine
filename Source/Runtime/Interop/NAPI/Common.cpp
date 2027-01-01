#include "Internal.h"

#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace AgentEngine::Interop::Detail
{
    namespace
    {
        constexpr napi_type_tag HubTypeTag{0x4147454E54485542ULL, 0x9E3779B97F4A7C17ULL};

        napi_value HubSymbol(napi_env Env)
        {
            napi_value Global = nullptr;
            napi_value Symbol = nullptr;
            napi_value For = nullptr;
            napi_value Name = nullptr;
            napi_value Key = nullptr;
            if (napi_get_global(Env, &Global) != napi_ok ||
                napi_get_named_property(Env, Global, "Symbol", &Symbol) != napi_ok ||
                napi_get_named_property(Env, Symbol, "for", &For) != napi_ok ||
                napi_create_string_utf8(Env, "AgentEngine.EnvTypeHub", NAPI_AUTO_LENGTH, &Name) != napi_ok ||
                napi_call_function(Env, Symbol, For, 1, &Name, &Key) != napi_ok)
                return nullptr;
            return Key;
        }

        EnvTypeHub* GetPublishedHub(napi_env Env)
        {
            napi_value Global = nullptr;
            napi_value Key = HubSymbol(Env);
            napi_value Existing = nullptr;
            if (!Key || napi_get_global(Env, &Global) != napi_ok ||
                napi_get_property(Env, Global, Key, &Existing) != napi_ok)
                return nullptr;
            napi_valuetype Kind = napi_undefined;
            if (napi_typeof(Env, Existing, &Kind) != napi_ok ||
                (Kind != napi_object && Kind != napi_external))
                return nullptr;
            bool bMatch = false;
            if (napi_check_object_type_tag(Env, Existing, &HubTypeTag, &bMatch) != napi_ok || !bMatch)
                return nullptr;
            void* Raw = nullptr;
            if (napi_get_value_external(Env, Existing, &Raw) != napi_ok || !Raw)
                return nullptr;
            return static_cast<EnvTypeHub*>(Raw);
        }

        void PublishHub(napi_env Env, const std::shared_ptr<EnvTypeHub>& Hub)
        {
            napi_value Global = nullptr;
            napi_value Key = HubSymbol(Env);
            napi_value Handle = nullptr;
            if (!Key || napi_get_global(Env, &Global) != napi_ok ||
                napi_create_external(Env, Hub.get(), nullptr, nullptr, &Handle) != napi_ok ||
                napi_type_tag_object(Env, Handle, &HubTypeTag) != napi_ok)
                throw std::runtime_error("Failed to publish EnvTypeHub");
            if (napi_set_property(Env, Global, Key, Handle) != napi_ok)
                throw std::runtime_error("Failed to publish EnvTypeHub");
        }

        void ClearPublishedHub(napi_env Env, const EnvTypeHub* Hub)
        {
            // 环境清理钩子没有 V8 handle scope；任何创建/读取 JS 值的 N-API 调用都必须自带 scope。
            napi_handle_scope Scope = nullptr;
            const bool bScope = napi_open_handle_scope(Env, &Scope) == napi_ok;
            const auto CloseScope = [&]
            {
                if (bScope)
                    napi_close_handle_scope(Env, Scope);
            };
            napi_value Global = nullptr;
            napi_value Key = HubSymbol(Env);
            napi_value Existing = nullptr;
            if (!Key || napi_get_global(Env, &Global) != napi_ok ||
                napi_get_property(Env, Global, Key, &Existing) != napi_ok)
            {
                CloseScope();
                return;
            }
            napi_valuetype Kind = napi_undefined;
            if (napi_typeof(Env, Existing, &Kind) != napi_ok || Kind != napi_external)
            {
                CloseScope();
                return;
            }
            void* Raw = nullptr;
            if (napi_get_value_external(Env, Existing, &Raw) == napi_ok && Raw == Hub)
            {
                napi_value Undefined = nullptr;
                if (napi_get_undefined(Env, &Undefined) == napi_ok)
                    napi_set_property(Env, Global, Key, Undefined);
            }
            CloseScope();
        }
    }

    void Check(napi_status Status, std::string_view Operation)
    {
        if (Status != napi_ok)
            throw std::runtime_error(std::string(Operation) + " failed (napi_status " +
                                     std::to_string(static_cast<int>(Status)) + ")");
    }

    Runtime::Runtime(Registry Source, std::shared_ptr<EnvTypeHub> InHub)
        : ModuleTypes(std::move(Source)), Hub(std::move(InHub)), Types(*Hub->Types)
    {
        ModuleTypes.Resolve();
        for (const auto& Export : Types.TypeExports())
        {
            if (const auto* Native = Types.Find(Export.NativeName))
                NativeTypes.emplace(Export.NativeType, Native);
            TypeExports.emplace(Export.NativeType, &Export);
        }
        for (const auto& Delegate : Types.Delegates())
            Delegates.emplace(Delegate.NativeType, &Delegate);
        RefreshFastScalars();
    }

    void Runtime::RefreshFastScalars()
    {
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
    namespace
    {
        void OnEnvironmentCleanup(void* Arg)
        {
            auto* Holder = static_cast<std::weak_ptr<Runtime>*>(Arg);
            if (!Holder)
                return;
            auto Owner = Holder->lock();
            delete Holder;
            if (Owner)
                Owner->ReleaseEnvironmentReferences(/*bFromCleanupHook=*/true);
        }

        void OnHubEnvironmentCleanup(void* Raw)
        {
            auto* Arg = static_cast<EnvTypeHub::CleanupArg*>(Raw);
            if (!Arg)
                return;
            auto Hub = Arg->Hub;
            napi_env Env = Arg->Env;
            if (Hub)
                Hub->DetachEnvironment(Env, /*bFromCleanupHook=*/true);
            delete Arg;
        }
    }

    void Runtime::RegisterEnvironmentCleanup()
    {
        if (CleanupHookArg || !Env)
            return;
        auto* Holder = new std::weak_ptr<Runtime>(shared_from_this());
        napi_status Status = napi_add_env_cleanup_hook(Env, OnEnvironmentCleanup, Holder);
        if (Status != napi_ok)
        {
            delete Holder;
            throw std::runtime_error("napi_add_env_cleanup_hook failed");
        }
        CleanupHookArg = Holder;
    }

    void Runtime::ReleaseEnvironmentReferences(bool bFromCleanupHook) noexcept
    {
        if (!EnvAlive.exchange(false, std::memory_order_acq_rel))
            return;
        if (std::this_thread::get_id() != Thread)
            return;
        if (!bFromCleanupHook && CleanupHookArg)
        {
            auto* Holder = static_cast<std::weak_ptr<Runtime>*>(CleanupHookArg);
            CleanupHookArg = nullptr;
            napi_remove_env_cleanup_hook(Env, OnEnvironmentCleanup, Holder);
            delete Holder;
        }
        else if (bFromCleanupHook)
        {
            CleanupHookArg = nullptr;
        }
        for (auto& [Name, Reference] : Constructors)
        {
            if (Reference)
                napi_delete_reference(Env, Reference);
            Reference = nullptr;
        }
        Constructors.clear();
        for (napi_ref Reference : DelegateCallbackRefs)
            if (Reference)
                napi_delete_reference(Env, Reference);
        DelegateCallbackRefs.clear();
        for (napi_ref* Reference : {&DelegateHandleConstructor, &DelegateConstructor,
                                   &MulticastDelegateConstructor, &EventDelegateConstructor})
        {
            if (*Reference)
                napi_delete_reference(Env, *Reference);
            *Reference = nullptr;
        }
    }

    Runtime::~Runtime()
    {
        ReleaseEnvironmentReferences();
    }

    EnvTypeHub::~EnvTypeHub()
    {
        std::vector<CleanupArg*> Args;
        {
            std::lock_guard Lock(Mutex);
            for (auto& [Env, Arg] : CleanupArgs)
                Args.push_back(Arg);
            CleanupArgs.clear();
            Environments.clear();
        }
        for (auto* Arg : Args)
        {
            if (!Arg)
                continue;
            napi_remove_env_cleanup_hook(Arg->Env, OnHubEnvironmentCleanup, Arg);
            delete Arg;
        }
        for (auto& [Key, Entry] : Identity)
            if (Entry.Reference && Entry.Env)
                napi_delete_reference(Entry.Env, Entry.Reference);
        Identity.clear();
        std::lock_guard Lock(Mutex);
        Runtimes.clear();
    }

    std::shared_ptr<EnvTypeHub> GetOrCreateEnvTypeHub(napi_env Env)
    {
        if (!Env)
            return nullptr;
        if (auto* Existing = GetPublishedHub(Env))
        {
            auto Hub = Existing->shared_from_this();
            Hub->AddEnvironment(Env);
            return Hub;
        }
        auto Hub = std::make_shared<EnvTypeHub>();
        Hub->AddEnvironment(Env);
        PublishHub(Env, Hub);
        return Hub;
    }

    void EnvTypeHub::AddEnvironment(napi_env Env)
    {
        std::lock_guard Lock(Mutex);
        if (!Env || Environments.contains(Env))
            return;
        auto* Arg = new CleanupArg{shared_from_this(), Env};
        if (napi_add_env_cleanup_hook(Env, OnHubEnvironmentCleanup, Arg) != napi_ok)
        {
            delete Arg;
            throw std::runtime_error("napi_add_env_cleanup_hook failed for type hub");
        }
        Environments.insert(Env);
        CleanupArgs.emplace(Env, Arg);
    }

    void EnvTypeHub::DetachEnvironment(napi_env Env, bool bFromCleanupHook)
    {
        std::vector<IdentityEntry> Removed;
        CleanupArg* Arg = nullptr;
        {
            std::lock_guard Lock(Mutex);
            Environments.erase(Env);
            if (bFromCleanupHook)
            {
                CleanupArgs.erase(Env);
            }
            else if (auto It = CleanupArgs.find(Env); It != CleanupArgs.end())
            {
                Arg = It->second;
                CleanupArgs.erase(It);
            }
            for (auto It = Identity.begin(); It != Identity.end();)
            {
                if (It->second.Env == Env)
                {
                    Removed.push_back(It->second);
                    It = Identity.erase(It);
                }
                else
                    ++It;
            }
            if (Environments.empty())
                ClearPublishedHub(Env, this);
        }
        if (Arg)
        {
            napi_remove_env_cleanup_hook(Env, OnHubEnvironmentCleanup, Arg);
            delete Arg;
        }
        for (const auto& Entry : Removed)
            if (Entry.Reference)
                napi_delete_reference(Env, Entry.Reference);
    }

    RegistrationResult EnvTypeHub::Merge(const Registry& Module)
    {
        std::lock_guard Lock(Mutex);
        Registry Pending = *Types;
        if (auto Result = Pending.MergeFrom(Module); !Result)
            return Result;
        if (auto Result = Types->MergeFrom(Module); !Result)
            return Result;
        for (auto It = Runtimes.begin(); It != Runtimes.end();)
        {
            if (auto Runtime = It->lock())
            {
                Runtime->RefreshFastScalars();
                ++It;
            }
            else
                It = Runtimes.erase(It);
        }
        return {};
    }

    void EnvTypeHub::AddRuntime(const std::shared_ptr<Runtime>& Runtime)
    {
        std::lock_guard Lock(Mutex);
        for (auto It = Runtimes.begin(); It != Runtimes.end();)
        {
            if (It->expired())
                It = Runtimes.erase(It);
            else
                ++It;
        }
        Runtimes.push_back(Runtime);
    }

    NapiReference EnvTypeHub::FindConstructor(std::string_view Name)
    {
        std::lock_guard Lock(Mutex);
        for (auto It = Runtimes.begin(); It != Runtimes.end();)
        {
            auto Runtime = It->lock();
            if (!Runtime)
            {
                It = Runtimes.erase(It);
                continue;
            }
            if (auto Constructor = Runtime->Constructors.find(Name); Constructor != Runtime->Constructors.end())
                return NapiReference{Runtime->Env, Constructor->second};
            ++It;
        }
        return {};
    }

    void FinalizeExternal(napi_env, void* Data, void*)
    {
        DeleteTyped<ExternalData>(Data);
    }

    void FinalizeModule(napi_env, void* Data, void*)
    {
        // exports 对象可在普通 GC 中被回收；引用清理必须跟随 JS 环境清理钩子，而不是 exports。
        DeleteTyped<ModuleData>(Data);
    }

    ExternalData* MakeData(const std::shared_ptr<Runtime>& Runtime,
                           const Function* Function, const TypeExport* Type,
                           const Method* Method, const Property* Property,
                           const StaticValue* StaticValue)
    {
        return new ExternalData(Runtime, Function, nullptr, Type, Method, Property, StaticValue);
    }

    void OwnCallbackData(napi_env Env, napi_value Object, ExternalData* Data)
    {
        WrapTyped(Env, Object, Data, FinalizeExternal, "napi_wrap callback data");
    }

    namespace
    {
        thread_local std::shared_ptr<BorrowScope> CurrentBorrowScopeStorage;
    }

    void SetCurrentBorrowScope(std::shared_ptr<BorrowScope> Scope)
    {
        CurrentBorrowScopeStorage = std::move(Scope);
    }

    std::shared_ptr<BorrowScope> GetCurrentBorrowScope()
    {
        return CurrentBorrowScopeStorage;
    }

    BorrowCallGuard EnterBorrowScope(napi_env Env, const std::shared_ptr<BorrowScope>& Scope)
    {
        if (!Scope)
            return {};
        if (!Scope->TryEnter())
            DisposedError(Env);
        return BorrowCallGuard(Scope);
    }

    std::vector<BorrowCallGuard> ConvertedArguments::EnterBorrows(napi_env Env) const
    {
        std::vector<BorrowCallGuard> Guards;
        Guards.reserve(BorrowScopes.size());
        for (const auto& Scope : BorrowScopes)
        {
            if (!Scope)
                continue;
            bool bSeen = false;
            for (const auto& Existing : Guards)
                if (Existing.Scope == Scope)
                {
                    bSeen = true;
                    break;
                }
            if (!bSeen)
                Guards.push_back(EnterBorrowScope(Env, Scope));
        }
        return Guards;
    }

    PreparedMethodCall PrepareMethodCall(napi_env Env, Runtime& Runtime, const CallbackArgs& CallArgs,
                                         const TypeExport& TypeEntry, const Method& MethodEntry,
                                         const MethodInfo& NativeMethod,
                                         bool bRetainLifetimes, const TypeInfo* ExpectedType)
    {
        PreparedMethodCall Prepared;
        if (!NativeMethod.bStatic)
        {
            Prepared.Instance = &GetObject(Env, CallArgs.This);
            if (bRetainLifetimes && Prepared.Instance->Borrow)
                throw Error("INVALID_VALUE",
                            "Temporary borrowed object from a cross-thread override cannot be passed to an async call");
            if (Prepared.Instance->Native.Type != TypeEntry.NativeType)
                throw Error("INVALID_VALUE", "Class object type mismatch");
            if (Prepared.Instance->ScriptProxy && MethodEntry.PureVirtual)
                throw Error("INVALID_VALUE", "Pure virtual method cannot be called directly");
            Prepared.Receiver = Prepared.Instance->Native;
            Prepared.Receiver.Owned.reset();
            Prepared.Receiver.Lifetime = Prepared.Instance->Owned;
            if (ExpectedType && Prepared.Receiver.Type != ExpectedType->NativeType)
            {
                auto Upcast = Runtime.Types.Types().Upcast(
                    Prepared.Receiver.Type, Prepared.Receiver.Pointer, Prepared.Receiver.ReadOnly,
                    ExpectedType->NativeType);
                if (!Upcast)
                    throw Error("INVALID_VALUE", "Class object type mismatch");
                Prepared.Receiver.Pointer = Upcast->Address();
                Prepared.Receiver.Type = ExpectedType->NativeType;
            }
        }
        std::size_t Count = CallArgs.Count;
        napi_value* Values = CallArgs.Values;
        while (Count > NativeMethod.RequiredArguments && IsUndefined(Env, Values[Count - 1]))
            --Count;
        if (Count < NativeMethod.RequiredArguments || Count > NativeMethod.ParameterTypes.size())
            throw std::runtime_error("Argument count mismatch for method '" + MethodEntry.Name + "'");
        Prepared.Args = ConvertArguments(Env, Runtime, NativeMethod.ParameterTypes, Count, Values,
                                         MethodEntry.ParameterNames, bRetainLifetimes);
        if (!NativeMethod.bStatic)
        {
            if (Prepared.Instance->Disposed || !Prepared.Instance->Native.Pointer)
                DisposedError(Env);
            if (bRetainLifetimes && Prepared.Instance->Borrow)
                throw Error("INVALID_VALUE",
                            "Temporary borrowed object from a cross-thread override cannot be passed to an async call");
            if (Prepared.Instance->Native.Type != TypeEntry.NativeType)
                throw Error("INVALID_VALUE", "Class object type mismatch");
        }
        if (!bRetainLifetimes)
        {
            // 参数转换（可能执行 JS getter）全部完成后才进入 BorrowScope，避免超时清理与 JS getter 循环等待。
            if (!NativeMethod.bStatic)
                Prepared.ReceiverGuard = EnterBorrowScope(Env, Prepared.Instance->Borrow);
            Prepared.ArgGuards = Prepared.Args.EnterBorrows(Env);
        }
        return Prepared;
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

    bool HasOwn(napi_env Env, napi_value Object, std::string_view Name)
    {
        std::string Storage;
        const char* Key = NulString(Name, Storage);
        bool Result = false;
        Check(napi_has_named_property(Env, Object, Key, &Result),
              "napi_has_named_property");
        return Result;
    }

    napi_value GetProperty(napi_env Env, napi_value Object, std::string_view Name)
    {
        std::string Storage;
        const char* Key = NulString(Name, Storage);
        napi_value Result;
        Check(napi_get_named_property(Env, Object, Key, &Result),
              "napi_get_named_property");
        return Result;
    }

    void SetProperty(napi_env Env, napi_value Object, std::string_view Name, napi_value Value)
    {
        std::string Storage;
        const char* Key = NulString(Name, Storage);
        Check(napi_set_named_property(Env, Object, Key, Value),
              "napi_set_named_property");
    }

    napi_value CreateJsError(napi_env Env, std::string_view Code, std::string_view Message,
                             std::string_view Name, bool bTypeError)
    {
        napi_value Error = nullptr;
        napi_value MessageValue = String(Env, Message);
        Check(bTypeError ? napi_create_type_error(Env, nullptr, MessageValue, &Error)
                         : napi_create_error(Env, nullptr, MessageValue, &Error),
              bTypeError ? "napi_create_type_error" : "napi_create_error");
        SetProperty(Env, Error, "code", String(Env, Code));
        SetProperty(Env, Error, "name", String(Env, Name));
        return Error;
    }

    void ThrowJsError(napi_env Env, std::string_view Code, std::string_view Message,
                      std::string_view Name, bool bTypeError)
    {
        try
        {
            napi_value Error = CreateJsError(Env, Code, Message, Name, bTypeError);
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

    static const PropertyInfo* FindProperty(Runtime& Runtime, const TypeInfo* Type, std::string_view Name,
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

    static const MethodInfo* FindMethod(Runtime& Runtime, const TypeInfo* Type, std::string_view Name,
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
}
