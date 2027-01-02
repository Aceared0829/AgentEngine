#include "Internal.h"

#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

namespace AgentEngine::Interop::Detail
{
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
        if (Env)
            ::AgentEngine::Interop::CancelBridgedAsync(Env);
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
}
