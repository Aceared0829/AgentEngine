#include <AgentEngine/Core/Async/Cancellation.h>

#include <atomic>
#include <cstdio>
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
        FCancellationSource Source;
        auto Token = Source.Token();
        auto Copy = Token;
        Expect(!Token.IsCancelled(), "new token is not cancelled");
        int Calls = 0;
        auto Handle = Token.Register([&] { ++Calls; });
        Expect(Handle.IsValid(), "registered live callback returns valid handle");
        Source.Cancel();
        Expect(Token.IsCancelled() && Copy.IsCancelled(), "cancel is visible through token copies");
        Expect(Calls == 1, "registered callback runs once on cancel");
        Expect(!Handle.IsValid(), "handle becomes invalid after cancel");
        Source.Cancel();
        Expect(Calls == 1, "cancel is idempotent");
    }

    {
        FCancellationSource Source;
        auto Token = Source.Token();
        Source.Cancel();
        int Calls = 0;
        auto Handle = Token.Register([&] { ++Calls; });
        Expect(Calls == 1, "already-cancelled token invokes callback immediately");
        Expect(!Handle.IsValid(), "already-cancelled registration returns invalid handle");
    }

    {
        FCancellationSource Source;
        auto Token = Source.Token();
        int SecondCalls = 0;
        (void)Token.Register([] { throw 42; });
        (void)Token.Register([&] { ++SecondCalls; });
        Source.Cancel();
        Expect(SecondCalls == 1, "callback exception is isolated from later callbacks");
    }

    {
        FCancellationToken Token;
        int Calls = 0;
        {
            FCancellationSource Source;
            Token = Source.Token();
            (void)Token.Register([&] { ++Calls; });
        }
        Expect(Calls == 1, "source destructor triggers cancellation");
        Expect(Token.IsCancelled(), "token remains cancelled after source destruction");
    }

    {
        FCancellationSource Source;
        auto Token = Source.Token();
        std::atomic<int> Calls{0};
        constexpr int Threads = 8;
        std::vector<std::thread> Workers;
        for (int Index = 0; Index < Threads; ++Index)
        {
            Workers.emplace_back([&, Index]
            {
                for (int Iteration = 0; Iteration < 100; ++Iteration)
                {
                    if (Index % 2 == 0)
                        (void)Token.Register([&] { Calls.fetch_add(1, std::memory_order_relaxed); });
                    else
                        Source.Cancel();
                }
            });
        }
        for (auto& Worker : Workers)
            Worker.join();
        Source.Cancel();
        Expect(Calls.load() > 0, "concurrent register/cancel invokes callbacks");
    }

    {
        FCancellationToken Default;
        Expect(!Default.IsCancelled(), "default token is never cancelled");
        auto Handle = Default.Register([] {});
        Expect(!Handle.IsValid(), "default token registration is invalid");
        Expect(!Default.Unregister(Handle), "default token unregister is safe");
    }

    {
        FCancellationSource Source;
        auto Token = Source.Token();
        int Calls = 0;
        auto Handle = Token.Register([&] { ++Calls; });
        Expect(Handle.IsValid(), "registered callback starts valid");
        Expect(Token.Unregister(Handle), "unregister removes a live callback");
        Expect(!Handle.IsValid(), "unregistered handle becomes invalid");
        Source.Cancel();
        Expect(Calls == 0, "unregistered callback is not invoked");
        Expect(!Token.Unregister(Handle), "unregister is idempotent");
    }

    return Failures == 0 ? 0 : 1;
}
