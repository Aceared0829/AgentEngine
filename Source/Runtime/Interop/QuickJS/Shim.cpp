#include <node_api.h>

#include <AgentEngine/Core/Async/ThreadPool.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

struct EnvEventLoop;

namespace
{
    struct PendingCall
    {
        std::shared_ptr<napi_threadsafe_function__> Function;
        void* Data = nullptr;
    };

    struct PendingCompletion
    {
        std::shared_ptr<napi_async_work__> Work;
        napi_status Status = napi_ok;
    };

    struct CleanupHookEntry
    {
        napi_env Env = nullptr;
        napi_cleanup_hook Hook = nullptr;
        void* Arg = nullptr;
    };
}

// Shim.h 将这两个句柄声明为不透明指针；这里提供实际定义。
// 对象本身由全局注册表与 shared_ptr 管理，外部线程在 ShutdownEnv 之后仍可安全持有引用。
struct napi_threadsafe_function__
{
    napi_env Env = nullptr;
    std::weak_ptr<EnvEventLoop> Loop;
    napi_threadsafe_function_call_js CallJs = nullptr;
    void* Context = nullptr;
    napi_finalize Finalize = nullptr;
    void* FinalizeData = nullptr;
    std::atomic<bool> Closing{false};
};

struct napi_async_work__
{
    napi_env Env = nullptr;
    std::weak_ptr<EnvEventLoop> Loop;
    napi_async_execute_callback Execute = nullptr;
    napi_async_complete_callback Complete = nullptr;
    void* Data = nullptr;
    bool bScheduled = false;
    bool bRunning = false;
    bool bCompletionQueued = false;
    bool bCompletionDelivered = false;
    bool bQueued = false;
    bool bDeleted = false;
};

struct EnvEventLoop
{
    std::mutex Mutex;
    std::condition_variable WorkDone;
    std::deque<PendingCall> Calls;
    std::deque<PendingCompletion> Completions;
    std::vector<std::shared_ptr<napi_threadsafe_function__>> Functions;
    std::vector<std::shared_ptr<napi_async_work__>> Works;
    std::vector<CleanupHookEntry> CleanupHooks;
    std::shared_ptr<AgentEngine::FThreadPool> Pool;
    bool bClosing = false;
    std::size_t PendingTasks = 0;
};

namespace
{
    std::mutex GRegistryMutex;
    std::unordered_map<napi_env, std::shared_ptr<EnvEventLoop>> GEnvs;
    std::unordered_map<napi_threadsafe_function, std::shared_ptr<napi_threadsafe_function__>> GTSFNs;
    std::unordered_map<napi_async_work, std::shared_ptr<napi_async_work__>> GWorks;

    std::shared_ptr<EnvEventLoop> GetEnvLoop(napi_env Env)
    {
        if (!Env)
            return nullptr;
        std::lock_guard Lock(GRegistryMutex);
        auto It = GEnvs.find(Env);
        if (It == GEnvs.end())
            return nullptr;
        return It->second;
    }

    std::shared_ptr<EnvEventLoop> GetOrCreateEnvLoop(napi_env Env)
    {
        if (!Env)
            return nullptr;
        {
            std::lock_guard Lock(GRegistryMutex);
            auto It = GEnvs.find(Env);
            if (It != GEnvs.end())
                return It->second;
        }
        auto Loop = std::make_shared<EnvEventLoop>();
        std::lock_guard Lock(GRegistryMutex);
        auto [It, bInserted] = GEnvs.emplace(Env, Loop);
        if (!bInserted)
            return It->second;
        return Loop;
    }

    std::shared_ptr<napi_threadsafe_function__> FindFunction(napi_threadsafe_function Handle)
    {
        if (!Handle)
            return nullptr;
        std::lock_guard Lock(GRegistryMutex);
        auto It = GTSFNs.find(Handle);
        if (It == GTSFNs.end())
            return nullptr;
        return It->second;
    }

    std::shared_ptr<napi_async_work__> FindWork(napi_async_work Handle)
    {
        if (!Handle)
            return nullptr;
        std::lock_guard Lock(GRegistryMutex);
        auto It = GWorks.find(Handle);
        if (It == GWorks.end())
            return nullptr;
        return It->second;
    }
}

extern "C"
{
    napi_status NAPI_CDECL napi_add_env_cleanup_hook(
        napi_env Env, napi_cleanup_hook Fun, void* Arg)
    {
        try
        {
            if (!Env || !Fun)
                return napi_invalid_arg;
            auto Loop = GetOrCreateEnvLoop(Env);
            if (!Loop)
                return napi_generic_failure;
            std::lock_guard Lock(Loop->Mutex);
            if (Loop->bClosing)
                return napi_closing;
            for (const auto& Entry : Loop->CleanupHooks)
                if (Entry.Env == Env && Entry.Hook == Fun && Entry.Arg == Arg)
                    return napi_ok;
            Loop->CleanupHooks.push_back(CleanupHookEntry{Env, Fun, Arg});
            return napi_ok;
        }
        catch (...)
        {
            return napi_generic_failure;
        }
    }

    napi_status NAPI_CDECL napi_remove_env_cleanup_hook(
        napi_env Env, napi_cleanup_hook Fun, void* Arg)
    {
        try
        {
            if (!Env || !Fun)
                return napi_invalid_arg;
            auto Loop = GetEnvLoop(Env);
            if (!Loop)
                return napi_ok;
            std::lock_guard Lock(Loop->Mutex);
            for (auto It = Loop->CleanupHooks.begin(); It != Loop->CleanupHooks.end(); ++It)
            {
                if (It->Env == Env && It->Hook == Fun && It->Arg == Arg)
                {
                    Loop->CleanupHooks.erase(It);
                    return napi_ok;
                }
            }
            return napi_ok;
        }
        catch (...)
        {
            return napi_generic_failure;
        }
    }

    napi_status NAPI_CDECL napi_create_threadsafe_function(
        napi_env Env, napi_value, napi_value, napi_value, size_t, size_t, void* FinalizeData,
        napi_finalize Finalize, void* Context, napi_threadsafe_function_call_js CallJs,
        napi_threadsafe_function* Result)
    {
        try
        {
            if (!Env || !Result || !CallJs)
                return napi_invalid_arg;
            auto Loop = GetOrCreateEnvLoop(Env);
            if (!Loop)
                return napi_generic_failure;
            auto Function = std::make_shared<napi_threadsafe_function__>();
            Function->Env = Env;
            Function->Loop = Loop;
            Function->CallJs = CallJs;
            Function->Context = Context;
            Function->Finalize = Finalize;
            Function->FinalizeData = FinalizeData;
            {
                std::lock_guard Lock(Loop->Mutex);
                if (Loop->bClosing)
                    return napi_closing;
                Loop->Functions.push_back(Function);
            }
            try
            {
                std::lock_guard Lock(GRegistryMutex);
                GTSFNs.emplace(Function.get(), Function);
            }
            catch (...)
            {
                std::lock_guard Lock(Loop->Mutex);
                auto& Functions = Loop->Functions;
                Functions.erase(std::remove(Functions.begin(), Functions.end(), Function),
                                Functions.end());
                return napi_generic_failure;
            }
            *Result = Function.get();
            return napi_ok;
        }
        catch (...)
        {
            return napi_generic_failure;
        }
    }

    napi_status NAPI_CDECL napi_call_threadsafe_function(
        napi_threadsafe_function Function, void* Data, napi_threadsafe_function_call_mode)
    {
        try
        {
            if (!Function)
                return napi_invalid_arg;
            auto Instance = FindFunction(Function);
            if (!Instance)
                return napi_closing;
            if (Instance->Closing.load(std::memory_order_acquire))
                return napi_closing;
            auto Loop = Instance->Loop.lock();
            if (!Loop)
                return napi_closing;
            std::lock_guard Lock(Loop->Mutex);
            if (Loop->bClosing || Instance->Closing.load(std::memory_order_acquire))
                return napi_closing;
            Loop->Calls.push_back(PendingCall{Instance, Data});
            return napi_ok;
        }
        catch (...)
        {
            return napi_generic_failure;
        }
    }

    napi_status NAPI_CDECL napi_unref_threadsafe_function(napi_env, napi_threadsafe_function)
    {
        try
        {
            return napi_ok;
        }
        catch (...)
        {
            return napi_generic_failure;
        }
    }

    napi_status NAPI_CDECL napi_create_async_work(
        napi_env Env, napi_value, napi_value, napi_async_execute_callback Execute,
        napi_async_complete_callback Complete, void* Data, napi_async_work* Result)
    {
        try
        {
            if (!Env || !Result || !Execute || !Complete)
                return napi_invalid_arg;
            auto Loop = GetOrCreateEnvLoop(Env);
            if (!Loop)
                return napi_generic_failure;
            auto Work = std::make_shared<napi_async_work__>();
            Work->Env = Env;
            Work->Loop = Loop;
            Work->Execute = Execute;
            Work->Complete = Complete;
            Work->Data = Data;
            {
                std::lock_guard Lock(Loop->Mutex);
                if (Loop->bClosing)
                    return napi_closing;
                Loop->Works.push_back(Work);
            }
            try
            {
                std::lock_guard Lock(GRegistryMutex);
                GWorks.emplace(Work.get(), Work);
            }
            catch (...)
            {
                std::lock_guard Lock(Loop->Mutex);
                auto& Works = Loop->Works;
                Works.erase(std::remove(Works.begin(), Works.end(), Work), Works.end());
                return napi_generic_failure;
            }
            *Result = Work.get();
            return napi_ok;
        }
        catch (...)
        {
            return napi_generic_failure;
        }
    }

    napi_status NAPI_CDECL napi_queue_async_work(napi_env Env, napi_async_work WorkHandle)
    {
        try
        {
            if (!Env || !WorkHandle)
                return napi_invalid_arg;
            auto Work = FindWork(WorkHandle);
            if (!Work || Work->Env != Env)
                return napi_invalid_arg;
            auto Loop = Work->Loop.lock();
            if (!Loop)
                return napi_closing;

            std::shared_ptr<AgentEngine::FThreadPool> Pool;
            {
                std::lock_guard Lock(Loop->Mutex);
                if (Loop->bClosing)
                    return napi_closing;
                if (Work->bDeleted)
                    return napi_invalid_arg;
                if (Work->bScheduled || Work->bRunning || Work->bCompletionQueued ||
                    Work->bCompletionDelivered)
                    return napi_generic_failure;
                if (!Loop->Pool)
                    Loop->Pool = std::make_shared<AgentEngine::FThreadPool>();
                Pool = Loop->Pool;
                Work->bScheduled = true;
                Work->bQueued = true;
                ++Loop->PendingTasks;
            }

            bool bSubmitted = false;
            try
            {
                bSubmitted = Pool->Submit([Loop, Work]()
                {
                    {
                        std::lock_guard Lock(Loop->Mutex);
                        if (Loop->bClosing)
                        {
                            Work->bScheduled = false;
                            Work->bRunning = false;
                            --Loop->PendingTasks;
                            Loop->WorkDone.notify_all();
                            return;
                        }
                        Work->bRunning = true;
                    }

                    try
                    {
                        Work->Execute(Work->Env, Work->Data);
                    }
                    catch (...)
                    {
                    }

                    {
                        std::lock_guard Lock(Loop->Mutex);
                        Work->bRunning = false;
                        Work->bScheduled = false;
                        if (Loop->bClosing)
                        {
                            --Loop->PendingTasks;
                            Loop->WorkDone.notify_all();
                            return;
                        }
                        try
                        {
                            Loop->Completions.push_back(PendingCompletion{Work, napi_ok});
                            Work->bCompletionQueued = true;
                        }
                        catch (...)
                        {
                            Work->bCompletionQueued = false;
                        }
                        --Loop->PendingTasks;
                        Loop->WorkDone.notify_all();
                    }
                });
            }
            catch (...)
            {
                bSubmitted = false;
            }

            if (!bSubmitted)
            {
                std::lock_guard Lock(Loop->Mutex);
                Work->bScheduled = false;
                Work->bRunning = false;
                Work->bQueued = false;
                --Loop->PendingTasks;
                Loop->WorkDone.notify_all();
                return napi_closing;
            }
            return napi_ok;
        }
        catch (...)
        {
            return napi_generic_failure;
        }
    }

    napi_status NAPI_CDECL napi_delete_async_work(napi_env Env, napi_async_work WorkHandle)
    {
        try
        {
            if (!Env || !WorkHandle)
                return napi_invalid_arg;
            auto Work = FindWork(WorkHandle);
            if (!Work || Work->Env != Env)
                return napi_invalid_arg;
            auto Loop = Work->Loop.lock();
            if (Loop)
            {
                std::lock_guard Lock(Loop->Mutex);
                if (Work->bScheduled || Work->bRunning || Work->bCompletionQueued)
                    return napi_generic_failure;
                Work->bDeleted = true;
                auto& Works = Loop->Works;
                Works.erase(std::remove(Works.begin(), Works.end(), Work), Works.end());
            }
            else
            {
                Work->bDeleted = true;
            }
            {
                std::lock_guard Lock(GRegistryMutex);
                auto It = GWorks.find(WorkHandle);
                if (It != GWorks.end() && It->second == Work)
                    GWorks.erase(It);
            }
            return napi_ok;
        }
        catch (...)
        {
            return napi_generic_failure;
        }
    }
}

namespace AgentEngine::Interop::QuickJS
{
    void AttachEnvThreadPool(napi_env Env, std::shared_ptr<AgentEngine::FThreadPool> Pool)
    {
        try
        {
            if (!Env || !Pool)
                return;
            auto Loop = GetOrCreateEnvLoop(Env);
            if (!Loop)
                return;
            std::lock_guard Lock(Loop->Mutex);
            if (!Loop->bClosing)
                Loop->Pool = std::move(Pool);
        }
        catch (...)
        {
        }
    }

    bool PumpEnv(napi_env Env)
    {
        try
        {
            auto Loop = GetEnvLoop(Env);
            if (!Loop)
                return false;

            PendingCall Call;
            PendingCompletion Completion;
            bool bHasCall = false;
            bool bHasCompletion = false;
            {
                std::lock_guard Lock(Loop->Mutex);
                if (!Loop->Calls.empty())
                {
                    Call = std::move(Loop->Calls.front());
                    Loop->Calls.pop_front();
                    bHasCall = true;
                }
                else if (!Loop->Completions.empty())
                {
                    Completion = std::move(Loop->Completions.front());
                    Loop->Completions.pop_front();
                    if (Completion.Work)
                    {
                        Completion.Work->bCompletionQueued = false;
                        Completion.Work->bCompletionDelivered = true;
                    }
                    bHasCompletion = true;
                }
            }
            if (!bHasCall && !bHasCompletion)
                return false;

            if (bHasCall)
            {
                if (!Call.Function)
                    return true;
                napi_env CallEnv = Call.Function->Env ? Call.Function->Env : Env;
                napi_threadsafe_function_call_js CallJs = Call.Function->CallJs;
                void* Context = Call.Function->Context;
                void* Data = Call.Data;
                napi_handle_scope Scope = nullptr;
                const bool bScope = CallEnv && napi_open_handle_scope(CallEnv, &Scope) == napi_ok;
                try
                {
                    if (CallJs)
                        CallJs(CallEnv, nullptr, Context, Data);
                }
                catch (...)
                {
                }
                if (bScope)
                    napi_close_handle_scope(CallEnv, Scope);
                return true;
            }

            if (!Completion.Work)
                return true;
            napi_env WorkEnv = Completion.Work->Env ? Completion.Work->Env : Env;
            napi_async_complete_callback Complete = Completion.Work->Complete;
            void* Data = Completion.Work->Data;
            napi_handle_scope Scope = nullptr;
            const bool bScope = WorkEnv && napi_open_handle_scope(WorkEnv, &Scope) == napi_ok;
            try
            {
                if (Complete)
                    Complete(WorkEnv, Completion.Status, Data);
            }
            catch (...)
            {
            }
            if (bScope)
                napi_close_handle_scope(WorkEnv, Scope);
            return true;
        }
        catch (...)
        {
            return false;
        }
    }

    void ShutdownEnv(napi_env Env)
    {
        try
        {
            auto Loop = GetEnvLoop(Env);
            if (!Loop)
                return;

            {
                std::lock_guard Lock(Loop->Mutex);
                Loop->bClosing = true;
                for (auto& Function : Loop->Functions)
                    if (Function)
                        Function->Closing.store(true, std::memory_order_release);
            }

            {
                std::unique_lock Lock(Loop->Mutex);
                Loop->WorkDone.wait(Lock, [&Loop] { return Loop->PendingTasks == 0; });
            }

            std::vector<std::shared_ptr<napi_async_work__>> LocalWorks;
            std::vector<std::shared_ptr<napi_threadsafe_function__>> LocalFunctions;
            {
                std::lock_guard Lock(Loop->Mutex);
                LocalWorks.swap(Loop->Works);
                LocalFunctions.swap(Loop->Functions);
                Loop->Completions.clear();
                Loop->Calls.clear();
            }

            // 只对确实已排队、尚未交付 Complete 的工作以 napi_cancelled 触发一次完成回调；
            // 从未排队的工作不触发 Complete。
            for (auto& Work : LocalWorks)
            {
                if (!Work)
                    continue;
                bool bNeedsComplete = false;
                {
                    std::lock_guard Lock(Loop->Mutex);
                    if (!Work->bDeleted && !Work->bCompletionDelivered &&
                        (Work->bQueued || Work->bScheduled || Work->bRunning ||
                         Work->bCompletionQueued))
                    {
                        Work->bScheduled = false;
                        Work->bRunning = false;
                        Work->bCompletionQueued = false;
                        Work->bCompletionDelivered = true;
                        bNeedsComplete = true;
                    }
                }
                if (!bNeedsComplete)
                    continue;
                napi_env WorkEnv = Work->Env ? Work->Env : Env;
                napi_async_complete_callback Complete = Work->Complete;
                void* Data = Work->Data;
                napi_handle_scope Scope = nullptr;
                const bool bScope = WorkEnv && napi_open_handle_scope(WorkEnv, &Scope) == napi_ok;
                try
                {
                    if (Complete)
                        Complete(WorkEnv, napi_cancelled, Data);
                }
                catch (...)
                {
                }
                if (bScope)
                    napi_close_handle_scope(WorkEnv, Scope);
            }

            for (auto& Function : LocalFunctions)
            {
                if (!Function)
                    continue;
                Function->Closing.store(true, std::memory_order_release);
                napi_env FunctionEnv = Function->Env ? Function->Env : Env;
                napi_finalize Finalize = Function->Finalize;
                void* FinalizeData = Function->FinalizeData;
                napi_handle_scope Scope = nullptr;
                const bool bScope = FunctionEnv && napi_open_handle_scope(FunctionEnv, &Scope) == napi_ok;
                try
                {
                    if (Finalize)
                        Finalize(FunctionEnv, FinalizeData, nullptr);
                }
                catch (...)
                {
                }
                if (bScope)
                    napi_close_handle_scope(FunctionEnv, Scope);
            }

            {
                std::lock_guard Lock(GRegistryMutex);
                for (auto& Function : LocalFunctions)
                    if (Function)
                        GTSFNs.erase(Function.get());
                for (auto& Work : LocalWorks)
                    if (Work)
                        GWorks.erase(Work.get());
            }

            // 清理钩子逐个在锁内弹出后于锁外执行：前序钩子可通过
            // napi_remove_env_cleanup_hook 移除尚未执行的后续钩子。
            for (;;)
            {
                CleanupHookEntry Entry;
                {
                    std::lock_guard Lock(Loop->Mutex);
                    if (Loop->CleanupHooks.empty())
                        break;
                    Entry = Loop->CleanupHooks.back();
                    Loop->CleanupHooks.pop_back();
                }
                napi_handle_scope Scope = nullptr;
                const bool bScope = Entry.Env && napi_open_handle_scope(Entry.Env, &Scope) == napi_ok;
                try
                {
                    if (Entry.Hook)
                        Entry.Hook(Entry.Arg);
                }
                catch (...)
                {
                }
                if (bScope)
                    napi_close_handle_scope(Entry.Env, Scope);
            }

            {
                std::lock_guard Lock(GRegistryMutex);
                auto It = GEnvs.find(Env);
                if (It != GEnvs.end() && It->second == Loop)
                    GEnvs.erase(It);
            }
            // Loop 由 shared_ptr 管理：若仍有外部线程持有 TSFN 引用，对象会延迟到其退出后释放。
        }
        catch (...)
        {
        }
    }
}
