#include "Internal.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace AgentEngine::Interop::Detail
{
    namespace
    {
        struct DispatcherState
        {
            std::atomic<bool> Closing{false};
            std::mutex Mutex;
            std::vector<ScriptTask> Queue;
        };

        class NapiDispatcher final : public ScriptDispatcher
        {
        public:
            NapiDispatcher(napi_env InEnv, napi_threadsafe_function InTsfn,
                           std::shared_ptr<DispatcherState> InState)
                : Env(InEnv), Tsfn(InTsfn), State(std::move(InState)),
                  ScriptThread(std::this_thread::get_id())
            {
            }

            ~NapiDispatcher() override
            {
                State->Closing.store(true);
                std::lock_guard Lock(State->Mutex);
                State->Queue.clear();
            }

            bool IsScriptThread() const override
            {
                return std::this_thread::get_id() == ScriptThread;
            }

            bool Post(ScriptTask Task) override
            {
                if (State->Closing.load())
                    return false;
                {
                    std::lock_guard Lock(State->Mutex);
                    if (State->Closing.load())
                        return false;
                    State->Queue.push_back(std::move(Task));
                }
                napi_status Status = napi_call_threadsafe_function(Tsfn, nullptr, napi_tsfn_nonblocking);
                if (Status == napi_ok)
                    return true;
                State->Closing.store(true);
                std::lock_guard Lock(State->Mutex);
                State->Queue.clear();
                return false;
            }

            std::expected<std::any, Error> InvokeSync(ScriptSyncTask Task) override
            {
                if (IsScriptThread())
                {
                    try
                    {
                        return Task();
                    }
                    catch (const Error& Exception)
                    {
                        return std::unexpected(Exception);
                    }
                    catch (const std::exception& Exception)
                    {
                        return std::unexpected(Error("INTERNAL_ERROR", Exception.what()));
                    }
                    catch (...)
                    {
                        return std::unexpected(Error("INTERNAL_ERROR", "Unknown exception in script task"));
                    }
                }
                if (State->Closing.load())
                    return std::unexpected(Error("INTERNAL_ERROR", "Script environment is closing"));
                enum class SyncStatus
                {
                    Pending,
                    Running,
                    Completed,
                    Cancelled,
                };
                struct SyncState
                {
                    std::mutex Mutex;
                    std::condition_variable Cv;
                    std::any Result;
                    std::string Code;
                    std::string Message;
                    SyncStatus Status = SyncStatus::Pending;
                };
                struct AbandonGuard
                {
                    std::shared_ptr<SyncState> Sync;
                    bool Disarmed = false;
                    ~AbandonGuard()
                    {
                        if (Disarmed || !Sync)
                            return;
                        {
                            std::lock_guard Lock(Sync->Mutex);
                            if (Sync->Status == SyncStatus::Pending)
                            {
                                Sync->Code = "INTERNAL_ERROR";
                                Sync->Message = "Script environment is closing";
                                Sync->Status = SyncStatus::Completed;
                            }
                        }
                        Sync->Cv.notify_all();
                    }
                };
                auto Sync = std::make_shared<SyncState>();
                if (!Post([Sync, Guard = std::make_shared<AbandonGuard>(Sync),
                           Task = std::move(Task)]() mutable
                {
                    {
                        std::lock_guard Lock(Sync->Mutex);
                        if (Sync->Status != SyncStatus::Pending)
                        {
                            Guard->Disarmed = true;
                            return;
                        }
                        Sync->Status = SyncStatus::Running;
                    }
                    std::any LocalResult;
                    std::string LocalCode;
                    std::string LocalMessage;
                    try
                    {
                        LocalResult = Task();
                    }
                    catch (const Error& Exception)
                    {
                        LocalCode = Exception.Code;
                        LocalMessage = Exception.what();
                    }
                    catch (const std::exception& Exception)
                    {
                        LocalCode = "INTERNAL_ERROR";
                        LocalMessage = Exception.what();
                    }
                    catch (...)
                    {
                        LocalCode = "INTERNAL_ERROR";
                        LocalMessage = "Unknown exception in script task";
                    }
                    {
                        std::lock_guard Lock(Sync->Mutex);
                        Sync->Result = std::move(LocalResult);
                        Sync->Code = std::move(LocalCode);
                        Sync->Message = std::move(LocalMessage);
                        Sync->Status = SyncStatus::Completed;
                        Guard->Disarmed = true;
                    }
                    Sync->Cv.notify_all();
                }))
                {
                    return std::unexpected(Error("INTERNAL_ERROR", "Script environment is closing"));
                }
                std::unique_lock Lock(Sync->Mutex);
                const bool bCompleted = Sync->Cv.wait_for(
                    Lock, std::chrono::seconds(5),
                    [&] { return Sync->Status == SyncStatus::Completed; });
                if (!bCompleted)
                {
                    // 无论任务仍排队还是已开始运行，超过五秒都必须返回超时错误，避免重入死锁永久挂起；
                    // 调用方负责释放借用作用域与维持 ProxyState 活动计数。
                    if (Sync->Status == SyncStatus::Pending)
                        Sync->Status = SyncStatus::Cancelled;
                    return std::unexpected(Error("INTERNAL_ERROR",
                                                 "ScriptDispatcher::InvokeSync timed out; possible deadlock"));
                }
                if (!Sync->Code.empty())
                    return std::unexpected(Error(Sync->Code, Sync->Message));
                return std::move(Sync->Result);
            }

        private:
            napi_env Env = nullptr;
            napi_threadsafe_function Tsfn = nullptr;
            std::shared_ptr<DispatcherState> State;
            std::thread::id ScriptThread{};
        };

        void FinalizeDispatcher(napi_env, void* Data, void*)
        {
            auto* Holder = static_cast<std::shared_ptr<DispatcherState>*>(Data);
            if (!Holder)
                return;
            auto State = *Holder;
            State->Closing.store(true);
            {
                std::lock_guard Lock(State->Mutex);
                State->Queue.clear();
            }
            delete Holder;
        }

        void CallDispatcher(napi_env Env, napi_value, void* Context, void*)
        {
            // Node 关闭时可能先调用 finalizer 释放 DispatcherState，再以空 env 排空剩余队列项。
            if (!Env || !Context)
                return;
            auto* State = static_cast<DispatcherState*>(Context);
            std::vector<ScriptTask> Tasks;
            {
                std::lock_guard Lock(State->Mutex);
                if (State->Closing.load())
                {
                    State->Queue.clear();
                    return;
                }
                Tasks.swap(State->Queue);
            }
            for (auto& Task : Tasks)
            {
                if (State->Closing.load())
                    break;
                try
                {
                    Task();
                }
                catch (...)
                {
                }
            }
        }
    }

    std::shared_ptr<ScriptDispatcher> CreateScriptDispatcher(napi_env Env)
    {
        auto State = std::make_shared<DispatcherState>();
        auto* Holder = new std::shared_ptr<DispatcherState>(State);
        napi_value ResourceName = nullptr;
        napi_status Status = napi_create_string_utf8(Env, "AgentEngineScriptDispatcher", NAPI_AUTO_LENGTH,
                                                     &ResourceName);
        if (Status != napi_ok)
        {
            delete Holder;
            throw std::runtime_error("napi_create_string_utf8 dispatcher failed");
        }
        napi_threadsafe_function Tsfn = nullptr;
        Status = napi_create_threadsafe_function(Env, nullptr, nullptr, ResourceName, 0, 1, Holder,
                                                 FinalizeDispatcher, State.get(), CallDispatcher, &Tsfn);
        if (Status != napi_ok)
        {
            delete Holder;
            throw std::runtime_error("napi_create_threadsafe_function failed (napi_status " +
                                     std::to_string(static_cast<int>(Status)) + ")");
        }
        Status = napi_unref_threadsafe_function(Env, Tsfn);
        if (Status != napi_ok)
        {
            // Unref only affects event-loop keepalive; the TSFN remains usable.
        }
        return std::make_shared<NapiDispatcher>(Env, Tsfn, std::move(State));
    }
}
