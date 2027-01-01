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
            // 缓存包含符号键的普通对象引用，清理钩子内不得再调用 Symbol.for 等 JS 函数；
            // QuickJS-NG 拒绝为 Symbol.for 符号创建引用，因此引用指向包装对象。
            napi_ref KeyReference = nullptr;
            napi_value KeyHolder = nullptr;
            if (napi_create_object(Env, &KeyHolder) == napi_ok &&
                napi_set_named_property(Env, KeyHolder, "key", Key) == napi_ok)
            {
                if (napi_create_reference(Env, KeyHolder, 1, &KeyReference) != napi_ok)
                    KeyReference = nullptr;
            }
            else
                KeyReference = nullptr;
            bool bStored = false;
            if (KeyReference)
            {
                std::lock_guard Lock(Hub->Mutex);
                if (auto It = Hub->CleanupArgs.find(Env); It != Hub->CleanupArgs.end())
                {
                    It->second->PublishedKey = KeyReference;
                    bStored = true;
                }
            }
            if (KeyReference && !bStored)
                napi_delete_reference(Env, KeyReference);
        }

        void ClearPublishedHub(napi_env Env, const EnvTypeHub* Hub, napi_ref KeyReference)
        {
            if (!Env || !Hub || !KeyReference)
                return;
            // 环境清理钩子没有 V8 handle scope；任何创建/读取 JS 值的 N-API 调用都必须自带 scope。
            napi_handle_scope Scope = nullptr;
            const bool bScope = napi_open_handle_scope(Env, &Scope) == napi_ok;
            const auto CloseScope = [&]
            {
                if (bScope)
                    napi_close_handle_scope(Env, Scope);
            };
            napi_value Global = nullptr;
            napi_value KeyHolder = nullptr;
            napi_value Key = nullptr;
            napi_value Existing = nullptr;
            if (napi_get_reference_value(Env, KeyReference, &KeyHolder) != napi_ok || !KeyHolder ||
                napi_get_named_property(Env, KeyHolder, "key", &Key) != napi_ok || !Key ||
                napi_get_global(Env, &Global) != napi_ok || !Global ||
                napi_get_property(Env, Global, Key, &Existing) != napi_ok || !Existing)
            {
                CloseScope();
                return;
            }
            napi_valuetype Kind = napi_undefined;
            if (napi_typeof(Env, Existing, &Kind) != napi_ok ||
                (Kind != napi_object && Kind != napi_external))
            {
                CloseScope();
                return;
            }
            bool bMatch = false;
            if (napi_check_object_type_tag(Env, Existing, &HubTypeTag, &bMatch) != napi_ok || !bMatch)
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

    Runtime::Runtime(Registry Source, std::shared_ptr<EnvTypeHub> InHub,
                     std::shared_ptr<const Registry> InSnapshot)
        : ModuleTypes(std::move(Source)), Hub(std::move(InHub))
    {
        if (InSnapshot)
        {
            TypeSnapshot = std::move(InSnapshot);
            if (Hub)
                SeenTypesGeneration = Hub->TypesGeneration.load(std::memory_order_acquire);
        }
        else if (Hub)
        {
            std::lock_guard Lock(Hub->Mutex);
            TypeSnapshot = Hub->Types;
            SeenTypesGeneration = Hub->TypesGeneration.load(std::memory_order_acquire);
        }
        if (!TypeSnapshot)
            TypeSnapshot = std::make_shared<Registry>();
        ModuleTypes.Resolve();
        RebuildTypeMaps();
    }

    void Runtime::RebuildTypeMaps()
    {
        NativeTypes.clear();
        TypeExports.clear();
        Delegates.clear();
        const Registry& Current = Types();
        for (const auto& Export : Current.TypeExports())
        {
            if (const auto* Native = Current.Find(Export.NativeName))
                NativeTypes.emplace(Export.NativeType, Native);
            TypeExports.emplace(Export.NativeType, &Export);
        }
        for (const auto& Delegate : Current.Delegates())
            Delegates.emplace(Delegate.NativeType, &Delegate);
        RefreshFastScalars();
    }

    void Runtime::AdoptTypesSnapshot(std::shared_ptr<const Registry> Snapshot)
    {
        if (!Snapshot || Snapshot == TypeSnapshot)
            return;
        TypeSnapshot = std::move(Snapshot);
        RebuildTypeMaps();
    }

    void Runtime::RefreshTypesSnapshot()
    {
        if (!Hub)
            return;
        const std::uint64_t Generation = Hub->TypesGeneration.load(std::memory_order_acquire);
        if (Generation == SeenTypesGeneration && TypeSnapshot)
            return;
        std::shared_ptr<const Registry> Current;
        std::uint64_t CurrentGeneration = 0;
        {
            std::lock_guard Lock(Hub->Mutex);
            Current = Hub->Types;
            CurrentGeneration = Hub->TypesGeneration.load(std::memory_order_acquire);
        }
        if (Current && Current != TypeSnapshot)
            AdoptTypesSnapshot(std::move(Current));
        SeenTypesGeneration = CurrentGeneration;
    }

    void Runtime::RefreshFastScalars()
    {
        auto Overridden = [&](std::type_index Type)
        {
            return Types().FindDescriptor(Type) || Types().FindNative(Type);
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

    EnvTypeHub::EnvTypeHub()
    {
        SnapshotHistory.push_back(Types);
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
            if (Arg->PublishedKey)
            {
                napi_delete_reference(Arg->Env, Arg->PublishedKey);
                Arg->PublishedKey = nullptr;
            }
            napi_remove_env_cleanup_hook(Arg->Env, OnHubEnvironmentCleanup, Arg);
            delete Arg;
        }
        std::vector<IdentityEntry> Entries;
        {
            std::lock_guard Lock(IdentityMutex);
            for (auto& [Key, Entry] : Identity)
                Entries.push_back(Entry);
            Identity.clear();
        }
        for (const auto& Entry : Entries)
        {
            if (Entry.Record)
                Entry.Record->IdentityReference = nullptr;
            if (Entry.Reference && Entry.Env)
                napi_delete_reference(Entry.Env, Entry.Reference);
        }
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
        CleanupArg* Arg = nullptr;
        {
            std::lock_guard Lock(Mutex);
            Environments.erase(Env);
            if (auto It = CleanupArgs.find(Env); It != CleanupArgs.end())
            {
                Arg = It->second;
                CleanupArgs.erase(It);
            }
        }
        napi_ref KeyReference = nullptr;
        if (Arg)
        {
            KeyReference = Arg->PublishedKey;
            Arg->PublishedKey = nullptr;
        }
        std::vector<IdentityEntry> Removed;
        {
            std::lock_guard Lock(IdentityMutex);
            for (auto It = Identity.begin(); It != Identity.end();)
            {
                if (It->second.Env == Env)
                {
                    if (It->second.Record)
                        It->second.Record->IdentityReference = nullptr;
                    Removed.push_back(It->second);
                    It = Identity.erase(It);
                }
                else
                    ++It;
            }
        }
        if (!bFromCleanupHook && Arg)
        {
            napi_remove_env_cleanup_hook(Env, OnHubEnvironmentCleanup, Arg);
            delete Arg;
        }
        for (const auto& Entry : Removed)
            if (Entry.Reference && Entry.Env)
                napi_delete_reference(Entry.Env, Entry.Reference);
        // 清理钩子内不得调用 JS 函数且不得持有 Hub->Mutex；global 不可用时静默忽略。
        ClearPublishedHub(Env, this, KeyReference);
        if (KeyReference)
            napi_delete_reference(Env, KeyReference);
    }

    RegistrationResult EnvTypeHub::PrepareTypes(const Registry& Module,
                                                std::shared_ptr<const Registry>& OutSnapshot)
    {
        std::shared_ptr<const Registry> Current;
        {
            std::lock_guard Lock(Mutex);
            Current = Types;
        }
        if (!Current)
            Current = std::make_shared<Registry>();
        auto Pending = std::make_shared<Registry>(*Current);
        if (auto Result = Pending->MergeFromInPlace(Module); !Result)
            return Result;
        OutSnapshot = std::move(Pending);
        return {};
    }

    void EnvTypeHub::CommitTypes(std::shared_ptr<const Registry> Snapshot)
    {
        if (!Snapshot)
            return;
        std::lock_guard Lock(Mutex);
        SnapshotHistory.push_back(Snapshot);
        Types = std::move(Snapshot);
        TypesGeneration.fetch_add(1, std::memory_order_release);
    }

    RegistrationResult EnvTypeHub::Merge(const Registry& Module)
    {
        std::shared_ptr<const Registry> Snapshot;
        if (auto Result = PrepareTypes(Module, Snapshot); !Result)
            return Result;
        CommitTypes(std::move(Snapshot));
        return {};
    }

    bool EnvTypeHub::InsertIdentity(const IdentityKey& Key, napi_env Env, napi_ref Reference,
                                    ObjectRecord* Record)
    {
        std::lock_guard Lock(IdentityMutex);
        auto [It, bInserted] = Identity.emplace(Key, IdentityEntry{Env, Reference, Record});
        if (!bInserted)
            return false;
        if (Record)
            Record->IdentityReference = Reference;
        return true;
    }

    void EnvTypeHub::RemoveIdentity(const IdentityKey& Key, napi_ref ExpectedReference,
                                    ObjectRecord* Self, bool bInvalidateSiblings,
                                    std::vector<std::pair<napi_env, napi_ref>>& OutReferences)
    {
        std::lock_guard Lock(IdentityMutex);
        if (auto It = Identity.find(Key); It != Identity.end())
        {
            const bool bMatches = It->second.Record == Self ||
                                  (ExpectedReference && It->second.Reference == ExpectedReference);
            if (bMatches)
            {
                if (It->second.Record)
                    It->second.Record->IdentityReference = nullptr;
                if (It->second.Reference)
                    OutReferences.emplace_back(It->second.Env, It->second.Reference);
                Identity.erase(It);
            }
        }
        if (Self)
            Self->IdentityReference = nullptr;
        if (!bInvalidateSiblings)
            return;
        for (auto It = Identity.begin(); It != Identity.end();)
        {
            // 同一地址的只读视图/基类视图都引用被释放对象；类型可能因向上转换而不同，
            // 因此按地址失效全部兄弟包装，避免留下悬空只读视图。
            if (It->first.Pointer == Key.Pointer &&
                It->second.Record != Self)
            {
                if (ObjectRecord* Sibling = It->second.Record)
                {
                    Sibling->Disposed = true;
                    Sibling->Native.Pointer = nullptr;
                    Sibling->IdentityReference = nullptr;
                }
                if (It->second.Reference)
                    OutReferences.emplace_back(It->second.Env, It->second.Reference);
                It = Identity.erase(It);
            }
            else
                ++It;
        }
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

    const TypeInfo* FindType(Runtime& Runtime, std::type_index Type)
    {
        if (const auto It = Runtime.NativeTypes.find(Type); It != Runtime.NativeTypes.end())
            return It->second;
        return Runtime.Types().FindNative(Type);
    }

    const TypeExport* FindExport(Runtime& Runtime, const TypeInfo* Native)
    {
        if (const auto It = Runtime.TypeExports.find(Native->NativeType); It != Runtime.TypeExports.end())
            return It->second;
        for (const auto& Entry : Runtime.Types().TypeExports())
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
            if (const auto* BaseType = Runtime.Types().Find(Base.Name))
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
            if (const auto* BaseType = Runtime.Types().Find(Base.Name))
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
}
