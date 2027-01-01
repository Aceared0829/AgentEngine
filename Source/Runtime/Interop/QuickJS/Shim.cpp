#include <node_api.h>

#include <AgentEngine/Core/Async/ThreadPool.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace
{
    struct EnvEventLoop;

    struct PendingCall
    {
        napi_threadsafe_function Function = nullptr;
        void* Data = nullptr;
    };

    struct PendingCompletion
    {
        napi_async_work Work = nullptr;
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
struct napi_threadsafe_function__
{
    napi_env Env = nullptr;
    EnvEventLoop* Loop = nullptr;
    napi_threadsafe_function_call_js CallJs = nullptr;
    void* Context = nullptr;
    napi_finalize Finalize = nullptr;
    void* FinalizeData = nullptr;
    std::atomic<bool> Closing{false};
};

struct napi_async_work__
{
    napi_env Env = nullptr;
    EnvEventLoop* Loop = nullptr;
    napi_async_execute_callback Execute = nullptr;
    napi_async_complete_callback Complete = nullptr;
    void* Data = nullptr;
    std::shared_ptr<std::atomic<bool>> Deleted = std::make_shared<std::atomic<bool>>(false);
    bool bScheduled = false;
    bool bRunning = false;
    bool bCompletionQueued = false;
    bool bCompletionDelivered = false;
};

namespace
{
    struct EnvEventLoop
    {
        std::mutex Mutex;
        std::condition_variable WorkDone;
        std::deque<PendingCall> Calls;
        std::deque<PendingCompletion> Completions;
        std::vector<napi_threadsafe_function> Functions;
        std::vector<napi_async_work> Works;
        std::vector<CleanupHookEntry> CleanupHooks;
        std::shared_ptr<AgentEngine::FThreadPool> Pool;
        bool bClosing = false;
        std::size_t PendingTasks = 0;
    };

    EnvEventLoop* GetEnvLoop(napi_env Env)
    {
        if (!Env)
            return nullptr;
        void* Data = nullptr;
        if (napi_get_instance_data(Env, &Data) != napi_ok)
            return nullptr;
        return static_cast<EnvEventLoop*>(Data);
    }

    EnvEventLoop* GetOrCreateEnvLoop(napi_env Env)
    {
        if (!Env)
            return nullptr;
        if (auto* Existing = GetEnvLoop(Env))
            return Existing;
        auto* Loop = new EnvEventLoop();
        if (napi_set_instance_data(Env, Loop, nullptr, nullptr) != napi_ok)
        {
            delete Loop;
            return nullptr;
        }
        return Loop;
    }
}

extern "C"
{
    napi_status NAPI_CDECL napi_add_env_cleanup_hook(
        napi_env Env, napi_cleanup_hook Fun, void* Arg)
    {
        if (!Env || !Fun)
            return napi_invalid_arg;
        auto* Loop = GetOrCreateEnvLoop(Env);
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

    napi_status NAPI_CDECL napi_remove_env_cleanup_hook(
        napi_env Env, napi_cleanup_hook Fun, void* Arg)
    {
        if (!Env || !Fun)
            return napi_invalid_arg;
        auto* Loop = GetEnvLoop(Env);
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

    napi_status NAPI_CDECL napi_create_threadsafe_function(
        napi_env Env, napi_value, napi_value, napi_value, size_t, size_t, void* FinalizeData,
        napi_finalize Finalize, void* Context, napi_threadsafe_function_call_js CallJs,
        napi_threadsafe_function* Result)
    {
        if (!Env || !Result || !CallJs)
            return napi_invalid_arg;
        auto* Loop = GetOrCreateEnvLoop(Env);
        if (!Loop)
            return napi_generic_failure;
        auto* Function = new napi_threadsafe_function__();
        Function->Env = Env;
        Function->Loop = Loop;
        Function->CallJs = CallJs;
        Function->Context = Context;
        Function->Finalize = Finalize;
        Function->FinalizeData = FinalizeData;
        {
            std::lock_guard Lock(Loop->Mutex);
            if (Loop->bClosing)
            {
                delete Function;
                return napi_closing;
            }
            Loop->Functions.push_back(Function);
        }
        *Result = Function;
        return napi_ok;
    }

    napi_status NAPI_CDECL napi_call_threadsafe_function(
        napi_threadsafe_function Function, void* Data, napi_threadsafe_function_call_mode)
    {
        if (!Function || !Function->Loop)
            return napi_invalid_arg;
        if (Function->Closing.load(std::memory_order_acquire))
            return napi_closing;
        EnvEventLoop* Loop = Function->Loop;
        std::lock_guard Lock(Loop->Mutex);
        if (Loop->bClosing || Function->Closing.load(std::memory_order_acquire))
            return napi_closing;
        Loop->Calls.push_back(PendingCall{Function, Data});
        return napi_ok;
    }

    napi_status NAPI_CDECL napi_unref_threadsafe_function(napi_env, napi_threadsafe_function)
    {
        return napi_ok;
    }

    napi_status NAPI_CDECL napi_create_async_work(
        napi_env Env, napi_value, napi_value, napi_async_execute_callback Execute,
        napi_async_complete_callback Complete, void* Data, napi_async_work* Result)
    {
        if (!Env || !Result || !Execute || !Complete)
            return napi_invalid_arg;
        auto* Loop = GetOrCreateEnvLoop(Env);
        if (!Loop)
            return napi_generic_failure;
        auto* Work = new napi_async_work__();
        Work->Env = Env;
        Work->Loop = Loop;
        Work->Execute = Execute;
        Work->Complete = Complete;
        Work->Data = Data;
        {
            std::lock_guard Lock(Loop->Mutex);
            if (Loop->bClosing)
            {
                delete Work;
                return napi_closing;
            }
            Loop->Works.push_back(Work);
        }
        *Result = Work;
        return napi_ok;
    }

    napi_status NAPI_CDECL napi_queue_async_work(napi_env Env, napi_async_work Work)
    {
        if (!Env || !Work || Work->Env != Env)
            return napi_invalid_arg;
        EnvEventLoop* Loop = Work->Loop;
        if (!Loop)
            return napi_invalid_arg;

        std::shared_ptr<AgentEngine::FThreadPool> Pool;
        {
            std::lock_guard Lock(Loop->Mutex);
            if (Loop->bClosing)
                return napi_closing;
            if (Work->bScheduled || Work->bCompletionQueued || Work->bCompletionDelivered)
                return napi_generic_failure;
            if (!Loop->Pool)
                Loop->Pool = std::make_shared<AgentEngine::FThreadPool>();
            Pool = Loop->Pool;
            Work->bScheduled = true;
            ++Loop->PendingTasks;
        }

        const bool bSubmitted = Pool->Submit([Loop, Work]()
        {
            {
                std::lock_guard Lock(Loop->Mutex);
                if (Loop->bClosing)
                {
                    Work->bScheduled = false;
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
                Work->bCompletionQueued = true;
                Loop->Completions.push_back(PendingCompletion{Work, napi_ok});
                --Loop->PendingTasks;
                Loop->WorkDone.notify_all();
            }
        });

        if (!bSubmitted)
        {
            std::lock_guard Lock(Loop->Mutex);
            Work->bScheduled = false;
            --Loop->PendingTasks;
            Loop->WorkDone.notify_all();
            return napi_closing;
        }
        return napi_ok;
    }

    napi_status NAPI_CDECL napi_delete_async_work(napi_env Env, napi_async_work Work)
    {
        if (!Env || !Work || Work->Env != Env)
            return napi_invalid_arg;
        EnvEventLoop* Loop = Work->Loop;
        if (!Loop)
        {
            Work->Deleted->store(true, std::memory_order_release);
            delete Work;
            return napi_ok;
        }
        {
            std::lock_guard Lock(Loop->Mutex);
            if (Work->bScheduled || Work->bRunning || Work->bCompletionQueued)
                return napi_generic_failure;
            for (auto It = Loop->Works.begin(); It != Loop->Works.end(); ++It)
            {
                if (*It == Work)
                {
                    Loop->Works.erase(It);
                    break;
                }
            }
        }
        Work->Deleted->store(true, std::memory_order_release);
        delete Work;
        return napi_ok;
    }
}

namespace AgentEngine::Interop::QuickJS
{
    void AttachEnvThreadPool(napi_env Env, std::shared_ptr<AgentEngine::FThreadPool> Pool)
    {
        if (!Env || !Pool)
            return;
        auto* Loop = GetOrCreateEnvLoop(Env);
        if (!Loop)
            return;
        std::lock_guard Lock(Loop->Mutex);
        if (!Loop->bClosing)
            Loop->Pool = std::move(Pool);
    }

    bool PumpEnv(napi_env Env)
    {
        EnvEventLoop* Loop = GetEnvLoop(Env);
        if (!Loop)
            return false;

        bool bWork = false;
        for (;;)
        {
            PendingCall Call;
            PendingCompletion Completion;
            bool bHasCall = false;
            bool bHasCompletion = false;
            {
                std::lock_guard Lock(Loop->Mutex);
                if (!Loop->Calls.empty())
                {
                    Call = Loop->Calls.front();
                    Loop->Calls.pop_front();
                    bHasCall = true;
                }
                else if (!Loop->Completions.empty())
                {
                    Completion = Loop->Completions.front();
                    Loop->Completions.pop_front();
                    if (Completion.Work)
                    {
                        Completion.Work->bCompletionQueued = false;
                        Completion.Work->bCompletionDelivered = true;
                    }
                    bHasCompletion = true;
                }
                else
                {
                    break;
                }
            }

            if (bHasCall)
            {
                napi_env CallEnv = Call.Function ? Call.Function->Env : Env;
                napi_threadsafe_function_call_js CallJs =
                    Call.Function ? Call.Function->CallJs : nullptr;
                void* Context = Call.Function ? Call.Function->Context : nullptr;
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
                bWork = true;
            }
            else if (bHasCompletion)
            {
                napi_env WorkEnv = Completion.Work ? Completion.Work->Env : Env;
                napi_async_complete_callback Complete =
                    Completion.Work ? Completion.Work->Complete : nullptr;
                void* Data = Completion.Work ? Completion.Work->Data : nullptr;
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
                bWork = true;
            }
        }
        return bWork;
    }

    void ShutdownEnv(napi_env Env)
    {
        EnvEventLoop* Loop = GetEnvLoop(Env);
        if (!Loop)
            return;

        {
            std::lock_guard Lock(Loop->Mutex);
            Loop->bClosing = true;
        }

        {
            std::unique_lock Lock(Loop->Mutex);
            Loop->WorkDone.wait(Lock, [Loop] { return Loop->PendingTasks == 0; });
        }

        std::vector<napi_async_work> LocalWorks;
        std::vector<napi_threadsafe_function> LocalFunctions;
        std::vector<CleanupHookEntry> LocalHooks;
        {
            std::lock_guard Lock(Loop->Mutex);
            LocalWorks.swap(Loop->Works);
            Loop->Completions.clear();
            LocalFunctions.swap(Loop->Functions);
            LocalHooks.swap(Loop->CleanupHooks);
            Loop->Calls.clear();
        }

        for (auto* Work : LocalWorks)
        {
            if (!Work)
                continue;
            auto Alive = Work->Deleted;
            if (Alive->load(std::memory_order_acquire))
                continue;
            {
                std::lock_guard Lock(Loop->Mutex);
                Work->bCompletionQueued = false;
                Work->bCompletionDelivered = true;
            }
            napi_env WorkEnv = Work->Env;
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
            if (!Alive->load(std::memory_order_acquire))
            {
                Alive->store(true, std::memory_order_release);
                delete Work;
            }
        }

        for (auto* Function : LocalFunctions)
        {
            if (!Function)
                continue;
            Function->Closing.store(true, std::memory_order_release);
            napi_handle_scope Scope = nullptr;
            const bool bScope = Function->Env &&
                                napi_open_handle_scope(Function->Env, &Scope) == napi_ok;
            try
            {
                if (Function->Finalize)
                    Function->Finalize(Function->Env, Function->FinalizeData, nullptr);
            }
            catch (...)
            {
            }
            if (bScope)
                napi_close_handle_scope(Function->Env, Scope);
            delete Function;
        }

        for (auto It = LocalHooks.rbegin(); It != LocalHooks.rend(); ++It)
        {
            napi_handle_scope Scope = nullptr;
            const bool bScope = It->Env && napi_open_handle_scope(It->Env, &Scope) == napi_ok;
            try
            {
                if (It->Hook)
                    It->Hook(It->Arg);
            }
            catch (...)
            {
            }
            if (bScope)
                napi_close_handle_scope(It->Env, Scope);
        }

        napi_set_instance_data(Env, nullptr, nullptr, nullptr);
        delete Loop;
    }
}
