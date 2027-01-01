#include <AgentEngine/Core/Async/ThreadPool.h>

#include <cstdio>
#include <exception>
#include <utility>

namespace AgentEngine
{
    struct FThreadPool::State : std::enable_shared_from_this<State>
    {
        void Start(std::size_t WorkerCount)
        {
            if (WorkerCount == 0)
                WorkerCount = std::thread::hardware_concurrency();
            if (WorkerCount == 0)
                WorkerCount = 1;
            Workers.reserve(WorkerCount);
            WorkerIds.reserve(WorkerCount);
            auto Self = shared_from_this();
            try
            {
                for (std::size_t Index = 0; Index < WorkerCount; ++Index)
                {
                    Workers.emplace_back([Self] { Self->WorkerLoop(); });
                    WorkerIds.push_back(Workers.back().get_id());
                }
            }
            catch (...)
            {
                Shutdown();
                throw;
            }
        }

        bool Submit(std::move_only_function<void()> Task)
        {
            if (!Task)
                return false;
            {
                std::lock_guard Lock(Mutex);
                if (bStopping)
                    return false;
                Queue.push_back(std::move(Task));
            }
            Available.notify_one();
            return true;
        }

        void Drain()
        {
            std::unique_lock Lock(Mutex);
            Drained.wait(Lock, [this] { return Queue.empty() && Active == 0; });
        }

        bool IsWorkerThreadLocked() const
        {
            const auto Current = std::this_thread::get_id();
            for (const auto& WorkerId : WorkerIds)
                if (WorkerId == Current)
                    return true;
            return false;
        }

        void Shutdown()
        {
            std::vector<std::thread> LocalWorkers;
            {
                std::unique_lock Lock(Mutex);
                if (bShutdown)
                    return;
                if (bShuttingDown)
                {
                    // A worker cannot wait for a shutdown that may be joining it.
                    if (IsWorkerThreadLocked())
                        return;
                    ShutdownDone.wait(Lock, [this] { return bShutdown; });
                    return;
                }
                bStopping = true;
                bShuttingDown = true;
                Available.notify_all();
                // 先把线程对象移出共享状态，后续 join/detach 只触碰局部副本。
                LocalWorkers.swap(Workers);
            }

            const auto Current = std::this_thread::get_id();
            for (auto& Worker : LocalWorkers)
            {
                if (!Worker.joinable())
                    continue;
                if (Worker.get_id() == Current)
                {
                    Worker.detach();
                    continue;
                }
                Worker.join();
            }

            {
                std::lock_guard Lock(Mutex);
                bShutdown = true;
                bShuttingDown = false;
            }
            ShutdownDone.notify_all();
        }

        bool IsStopped() const noexcept
        {
            std::lock_guard Lock(Mutex);
            return bStopping;
        }

        std::size_t WorkerCount() const noexcept
        {
            std::lock_guard Lock(Mutex);
            return WorkerIds.size();
        }

        void WorkerLoop()
        {
            for (;;)
            {
                {
                    std::move_only_function<void()> Task;
                    {
                        std::unique_lock Lock(Mutex);
                        Available.wait(Lock, [this] { return bStopping || !Queue.empty(); });
                        if (Queue.empty())
                        {
                            if (bStopping)
                                break;
                            continue;
                        }
                        Task = std::move(Queue.front());
                        Queue.pop_front();
                        ++Active;
                    }

                    try
                    {
                        Task();
                    }
                    catch (const std::exception& Exception)
                    {
                        std::fprintf(stderr, "FThreadPool task threw: %s\n", Exception.what());
                    }
                    catch (...)
                    {
                        std::fprintf(stderr, "FThreadPool task threw an unknown exception\n");
                    }
                }

                {
                    std::lock_guard Lock(Mutex);
                    --Active;
                    if (Queue.empty() && Active == 0)
                        Drained.notify_all();
                }
            }
        }

        mutable std::mutex Mutex;
        std::condition_variable Available;
        std::condition_variable Drained;
        std::condition_variable ShutdownDone;
        std::deque<std::move_only_function<void()>> Queue;
        std::vector<std::thread> Workers;
        // 线程启动后只读的 worker 标识；Shutdown 不再读写它，避免与 worker 竞争 std::thread。
        std::vector<std::thread::id> WorkerIds;
        std::size_t Active = 0;
        bool bStopping = false;
        bool bShutdown = false;
        bool bShuttingDown = false;
    };

    FThreadPool::FThreadPool(std::size_t WorkerCount)
        : SharedState(std::make_shared<State>())
    {
        SharedState->Start(WorkerCount);
    }

    FThreadPool::~FThreadPool()
    {
        if (SharedState)
            SharedState->Shutdown();
    }

    bool FThreadPool::Submit(std::move_only_function<void()> Task)
    {
        // 取本地引用，避免任务内部销毁 FThreadPool 后仍通过 this 访问共享状态。
        auto State = SharedState;
        return State && State->Submit(std::move(Task));
    }

    void FThreadPool::Drain()
    {
        auto State = SharedState;
        if (State)
            State->Drain();
    }

    void FThreadPool::Shutdown()
    {
        auto State = SharedState;
        if (State)
            State->Shutdown();
    }

    bool FThreadPool::IsStopped() const noexcept
    {
        auto State = SharedState;
        return State && State->IsStopped();
    }

    std::size_t FThreadPool::WorkerCount() const noexcept
    {
        auto State = SharedState;
        return State ? State->WorkerCount() : 0;
    }
}
