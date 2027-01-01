#include <AgentEngine/Core/Async/Cancellation.h>

#include <cstdio>
#include <exception>
#include <mutex>
#include <utility>
#include <vector>

namespace AgentEngine
{
    struct FCancellationToken::FState
    {
        struct FEntry
        {
            FDelegateHandle Handle;
            std::function<void()> Callback;
        };

        mutable std::mutex Mutex;
        bool bCancelled = false;
        std::vector<FEntry> Entries;
    };

    namespace
    {
        void ReportCancellationCallbackError() noexcept
        {
            std::fprintf(stderr, "FCancellationSource callback threw an exception\n");
        }
    }

    FCancellationToken::FCancellationToken(std::shared_ptr<FState> InState) noexcept
        : State(std::move(InState))
    {
    }

    bool FCancellationToken::IsCancelled() const noexcept
    {
        if (!State)
            return false;
        std::lock_guard Lock(State->Mutex);
        return State->bCancelled;
    }

    FDelegateHandle FCancellationToken::Register(std::function<void()> Callback) const
    {
        if (!State || !Callback)
            return {};

        bool bInvokeNow = false;
        FDelegateHandle Handle;
        {
            std::lock_guard Lock(State->Mutex);
            if (State->bCancelled)
                bInvokeNow = true;
            else
            {
                auto Token = std::make_shared<Detail::FDelegateHandleToken>();
                Handle = FDelegateHandle(Token);
                State->Entries.push_back(FState::FEntry{Handle, std::move(Callback)});
            }
        }

        if (bInvokeNow)
        {
            try
            {
                Callback();
            }
            catch (...)
            {
                ReportCancellationCallbackError();
            }
        }
        return Handle;
    }

    bool FCancellationToken::Unregister(FDelegateHandle Handle)
    {
        if (!State)
            return false;
        std::lock_guard Lock(State->Mutex);
        for (auto It = State->Entries.begin(); It != State->Entries.end(); ++It)
        {
            if (It->Handle.GetToken() != Handle.GetToken())
                continue;
            if (It->Handle.GetToken())
                It->Handle.GetToken()->Valid.store(false, std::memory_order_release);
            State->Entries.erase(It);
            return true;
        }
        return false;
    }

    FCancellationSource::FCancellationSource()
        : State(std::make_shared<FCancellationToken::FState>())
    {
    }

    FCancellationSource::~FCancellationSource()
    {
        Cancel();
    }

    FCancellationToken FCancellationSource::Token() const noexcept
    {
        return FCancellationToken(State);
    }

    bool FCancellationSource::IsCancelled() const noexcept
    {
        return Token().IsCancelled();
    }

    void FCancellationSource::Cancel() noexcept
    {
        if (!State)
            return;

        std::vector<FCancellationToken::FState::FEntry> Entries;
        {
            std::lock_guard Lock(State->Mutex);
            if (State->bCancelled)
                return;
            State->bCancelled = true;
            Entries.swap(State->Entries);
        }

        for (auto& Entry : Entries)
        {
            if (Entry.Handle.GetToken())
                Entry.Handle.GetToken()->Valid.store(false, std::memory_order_release);
            try
            {
                Entry.Callback();
            }
            catch (...)
            {
                ReportCancellationCallbackError();
            }
        }
    }
}
