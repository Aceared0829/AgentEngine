#include <AgentEngine/Core/Async/ThreadPool.h>

#include <atomic>
#include <cstdio>
#include <future>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

namespace
{
    int Failures = 0;

    void Expect(bool Condition, const char* Message)
    {
        if (Condition)
            return;
        ++Failures;
        std::fprintf(stderr, "FAIL: %s\n", Message);
    }
}

int main()
{
    using namespace AgentEngine;

    {
        FThreadPool Pool(4);
        Expect(Pool.WorkerCount() == 4, "configured worker count is honored");
        std::atomic<int> Sum{0};
        std::vector<std::thread::id> ThreadIds(4);
        std::atomic<int> Next{0};
        for (int Index = 0; Index < 64; ++Index)
        {
            bool bSubmitted = Pool.Submit([&, Index]
            {
                Sum.fetch_add(Index, std::memory_order_relaxed);
                const int Slot = Next.fetch_add(1, std::memory_order_relaxed);
                if (Slot < static_cast<int>(ThreadIds.size()))
                    ThreadIds[static_cast<std::size_t>(Slot)] = std::this_thread::get_id();
            });
            Expect(bSubmitted, "submit accepts task");
        }
        Pool.Drain();
        Expect(Sum.load() == 2016, "all submitted tasks ran before Drain returned");

        auto Payload = std::make_unique<int>(42);
        std::atomic<int> Moved{0};
        Expect(Pool.Submit([&, Data = std::move(Payload)]() mutable
        {
            Moved.store(*Data, std::memory_order_relaxed);
        }), "submit accepts move-only task");
        Pool.Drain();
        Expect(Moved.load() == 42, "move-only task preserved payload");

        Expect(Pool.Submit([] { throw std::runtime_error("expected thread pool test exception"); }),
               "throwing task is accepted");
        std::atomic<bool> AfterThrow{false};
        Expect(Pool.Submit([&] { AfterThrow.store(true, std::memory_order_relaxed); }),
               "task after throwing task is accepted");
        Pool.Drain();
        Expect(AfterThrow.load(), "exception in one task does not stop the pool");

        Pool.Shutdown();
        Expect(Pool.IsStopped(), "shutdown marks pool stopped");
        Expect(!Pool.Submit([] {}), "stopped pool rejects new tasks");
        Pool.Shutdown();
    }

    {
        FThreadPool Pool(1);
        std::atomic<int> Done{0};
        for (int Index = 0; Index < 8; ++Index)
            Pool.Submit([&] { Done.fetch_add(1, std::memory_order_relaxed); });
        Pool.Drain();
        Expect(Done.load() == 8, "single worker pool drains all queued tasks");
    }

    {
        FThreadPool DefaultPool;
        Expect(DefaultPool.WorkerCount() >= 1, "default worker count is at least one");
    }

    {
        auto Pool = std::make_shared<FThreadPool>(2);
        std::promise<void> Finished;
        auto Future = Finished.get_future();
        Expect(Pool->Submit([Pool = std::move(Pool), &Finished]() mutable
        {
            Pool->Shutdown();
            Pool.reset();
            Finished.set_value();
        }), "submit self-destroying shutdown task");
        Future.wait();
    }

    {
        FThreadPool Pool(4);
        std::atomic<int> Completed{0};
        for (int Index = 0; Index < 16; ++Index)
            Pool.Submit([&] { Completed.fetch_add(1, std::memory_order_relaxed); });
        std::thread First([&] { Pool.Shutdown(); });
        std::thread Second([&] { Pool.Shutdown(); });
        First.join();
        Second.join();
        Expect(Pool.IsStopped(), "concurrent shutdown leaves the pool stopped");
        Expect(Completed.load() == 16, "concurrent shutdown drains submitted tasks");
    }

    return Failures == 0 ? 0 : 1;
}
