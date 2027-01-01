#include <AgentEngine/Core/Async/ThreadPool.h>

#include <cstdio>
#include <exception>
#include <utility>

namespace AgentEngine
{
    FThreadPool::FThreadPool(std::size_t WorkerCount)
    {
        if (WorkerCount == 0)
            WorkerCount = std::thread::hardware_concurrency();
        if (WorkerCount == 0)
            WorkerCount = 1;
        Workers.reserve(WorkerCount);
        for (std::size_t Index = 0; Index < WorkerCount; ++Index)
            Workers.emplace_back([this] { WorkerLoop(); });
    }

    FThreadPool::~FThreadPool()
    {
        Shutdown();
    }

    bool FThreadPool::Submit(std::move_only_function<void()> Task)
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

    void FThreadPool::Drain()
    {
        std::unique_lock Lock(Mutex);
        Drained.wait(Lock, [this] { return Queue.empty() && Active == 0; });
    }

    void FThreadPool::Shutdown()
    {
        {
            std::lock_guard Lock(Mutex);
            if (bShutdown)
                return;
            bStopping = true;
        }
        Available.notify_all();

        const auto Current = std::this_thread::get_id();
        for (auto& Worker : Workers)
        {
            if (Worker.joinable() && Worker.get_id() != Current)
                Worker.join();
        }

        {
            std::lock_guard Lock(Mutex);
            bShutdown = true;
        }
        Drained.notify_all();
    }

    bool FThreadPool::IsStopped() const noexcept
    {
        std::lock_guard Lock(Mutex);
        return bStopping;
    }

    std::size_t FThreadPool::WorkerCount() const noexcept
    {
        return Workers.size();
    }

    void FThreadPool::WorkerLoop()
    {
        for (;;)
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

            {
                std::lock_guard Lock(Mutex);
                --Active;
                if (Queue.empty() && Active == 0)
                    Drained.notify_all();
            }
        }
    }
}
