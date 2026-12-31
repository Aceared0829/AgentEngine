#include <node_api.h>

#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

// Shim.h 将这两个句柄声明为不透明指针；这里提供实际定义。
struct napi_threadsafe_function__
{
    napi_env Env = nullptr;
    napi_threadsafe_function_call_js CallJs = nullptr;
    void* Context = nullptr;
    napi_finalize Finalize = nullptr;
    void* FinalizeData = nullptr;
    std::atomic<bool> Closing{false};
};

struct napi_async_work__
{
    napi_env Env = nullptr;
    napi_async_execute_callback Execute = nullptr;
    napi_async_complete_callback Complete = nullptr;
    void* Data = nullptr;
    std::thread Worker;
    std::shared_ptr<std::atomic<bool>> Deleted = std::make_shared<std::atomic<bool>>(false);
};

namespace
{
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

    std::mutex Mutex;
    std::deque<PendingCall> Calls;
    std::deque<PendingCompletion> Completions;
    std::vector<napi_threadsafe_function> Functions;
    std::vector<napi_async_work> Works;
    std::vector<CleanupHookEntry> CleanupHooks;
    std::atomic<bool> ShuttingDown{false};
}

extern "C"
{
    napi_status NAPI_CDECL napi_add_env_cleanup_hook(
        napi_env Env, napi_cleanup_hook Fun, void* Arg)
    {
        if (!Env || !Fun)
            return napi_invalid_arg;
        std::lock_guard Lock(Mutex);
        for (const auto& Entry : CleanupHooks)
            if (Entry.Env == Env && Entry.Hook == Fun && Entry.Arg == Arg)
                return napi_ok;
        CleanupHooks.push_back(CleanupHookEntry{Env, Fun, Arg});
        return napi_ok;
    }

    napi_status NAPI_CDECL napi_remove_env_cleanup_hook(
        napi_env Env, napi_cleanup_hook Fun, void* Arg)
    {
        if (!Env || !Fun)
            return napi_invalid_arg;
        std::lock_guard Lock(Mutex);
        for (auto It = CleanupHooks.begin(); It != CleanupHooks.end(); ++It)
        {
            if (It->Env == Env && It->Hook == Fun && It->Arg == Arg)
            {
                CleanupHooks.erase(It);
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
        if (!Result || !CallJs)
            return napi_invalid_arg;
        auto* Function = new napi_threadsafe_function__();
        Function->Env = Env;
        Function->CallJs = CallJs;
        Function->Context = Context;
        Function->Finalize = Finalize;
        Function->FinalizeData = FinalizeData;
        {
            std::lock_guard Lock(Mutex);
            Functions.push_back(Function);
        }
        *Result = Function;
        return napi_ok;
    }

    napi_status NAPI_CDECL napi_call_threadsafe_function(
        napi_threadsafe_function Function, void* Data, napi_threadsafe_function_call_mode)
    {
        if (!Function)
            return napi_invalid_arg;
        if (ShuttingDown.load() || Function->Closing.load())
            return napi_closing;
        {
            std::lock_guard Lock(Mutex);
            Calls.push_back(PendingCall{Function, Data});
        }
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
        if (!Result || !Execute || !Complete)
            return napi_invalid_arg;
        auto* Work = new napi_async_work__();
        Work->Env = Env;
        Work->Execute = Execute;
        Work->Complete = Complete;
        Work->Data = Data;
        {
            std::lock_guard Lock(Mutex);
            Works.push_back(Work);
        }
        *Result = Work;
        return napi_ok;
    }

    napi_status NAPI_CDECL napi_queue_async_work(napi_env, napi_async_work Work)
    {
        if (!Work)
            return napi_invalid_arg;
        if (ShuttingDown.load())
            return napi_closing;
        Work->Worker = std::thread([Work]()
        {
            try
            {
                Work->Execute(Work->Env, Work->Data);
            }
            catch (...)
            {
            }
            if (ShuttingDown.load())
                return;
            std::lock_guard Lock(Mutex);
            Completions.push_back(PendingCompletion{Work, napi_ok});
        });
        return napi_ok;
    }

    napi_status NAPI_CDECL napi_delete_async_work(napi_env, napi_async_work Work)
    {
        if (!Work)
            return napi_invalid_arg;
        if (Work->Worker.joinable())
            Work->Worker.join();
        {
            std::lock_guard Lock(Mutex);
            for (auto It = Works.begin(); It != Works.end(); ++It)
            {
                if (*It == Work)
                {
                    Works.erase(It);
                    break;
                }
            }
        }
        Work->Deleted->store(true);
        delete Work;
        return napi_ok;
    }
}

namespace AgentEngine::Interop::QuickJS
{
    bool PumpPending()
    {
        bool bWork = false;
        for (;;)
        {
            PendingCall Call;
            PendingCompletion Completion;
            bool bHasCall = false;
            bool bHasCompletion = false;
            {
                std::lock_guard Lock(Mutex);
                if (!Calls.empty())
                {
                    Call = Calls.front();
                    Calls.pop_front();
                    bHasCall = true;
                }
                else if (!Completions.empty())
                {
                    Completion = Completions.front();
                    Completions.pop_front();
                    bHasCompletion = true;
                }
                else
                {
                    break;
                }
            }
            if (bHasCall)
            {
                napi_env Env = Call.Function ? Call.Function->Env : nullptr;
                napi_handle_scope Scope = nullptr;
                const bool bScope = Env && napi_open_handle_scope(Env, &Scope) == napi_ok;
                if (Call.Function && Call.Function->CallJs)
                    Call.Function->CallJs(Env, nullptr, Call.Function->Context, Call.Data);
                if (bScope)
                    napi_close_handle_scope(Env, Scope);
                bWork = true;
            }
            else if (bHasCompletion)
            {
                napi_env Env = Completion.Work ? Completion.Work->Env : nullptr;
                napi_handle_scope Scope = nullptr;
                const bool bScope = Env && napi_open_handle_scope(Env, &Scope) == napi_ok;
                if (Completion.Work && Completion.Work->Complete)
                    Completion.Work->Complete(Env, Completion.Status, Completion.Work->Data);
                if (bScope)
                    napi_close_handle_scope(Env, Scope);
                bWork = true;
            }
        }
        return bWork;
    }

    void ShutdownPending()
    {
        ShuttingDown.store(true);
        std::vector<napi_threadsafe_function> LocalFunctions;
        std::vector<napi_async_work> LocalWorks;
        {
            std::lock_guard Lock(Mutex);
            LocalFunctions.swap(Functions);
            LocalWorks.swap(Works);
            Calls.clear();
            Completions.clear();
        }
        // 先等待并取消异步工作，避免工作线程在 TSFN 释放后仍调用 Post。
        for (auto* Work : LocalWorks)
        {
            if (Work->Worker.joinable())
                Work->Worker.join();
            // 未完成的异步工作必须以 cancelled 走完 Complete，让适配层释放 AsyncState
            // 并拒绝 Promise；Complete 自己会调用 napi_delete_async_work。
            auto Alive = Work->Deleted;
            napi_env Env = Work->Env;
            napi_handle_scope Scope = nullptr;
            const bool bScope = Env && napi_open_handle_scope(Env, &Scope) == napi_ok;
            try
            {
                if (Work->Complete)
                    Work->Complete(Env, napi_cancelled, Work->Data);
            }
            catch (...)
            {
            }
            if (bScope)
                napi_close_handle_scope(Env, Scope);
            if (!Alive->load())
                delete Work;
        }
        for (auto* Function : LocalFunctions)
        {
            Function->Closing.store(true);
            napi_handle_scope Scope = nullptr;
            const bool bScope = Function->Env &&
                                napi_open_handle_scope(Function->Env, &Scope) == napi_ok;
            if (Function->Finalize)
                Function->Finalize(Function->Env, Function->FinalizeData, nullptr);
            if (bScope)
                napi_close_handle_scope(Function->Env, Scope);
            delete Function;
        }
        std::vector<CleanupHookEntry> LocalHooks;
        {
            std::lock_guard Lock(Mutex);
            LocalHooks.swap(CleanupHooks);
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
        {
            std::lock_guard Lock(Mutex);
            Calls.clear();
            Completions.clear();
        }
        ShuttingDown.store(false);
    }
}
