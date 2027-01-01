#include "HostInternal.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace AgentEngine::Interop::QuickJS
{
    void Host::Impl::FreeTimer(JSContext* Ctx, TimerEntry& Entry)
    {
        if (!Ctx)
            return;
        if (!JS_IsUndefined(Entry.Callback))
            JS_FreeValue(Ctx, Entry.Callback);
        Entry.Callback = JS_UNDEFINED;
        for (JSValue Arg : Entry.Args)
            JS_FreeValue(Ctx, Arg);
        Entry.Args.clear();
    }

    void Host::Impl::ClearTimer(JSContext* Ctx, std::uint32_t Id)
    {
        auto It = Timers.find(Id);
        if (It == Timers.end())
            return;
        FreeTimer(Ctx, It->second);
        Timers.erase(It);
    }

    void Host::Impl::ClearTimers(JSContext* Ctx)
    {
        if (!Ctx)
            return;
        for (auto& [Id, Entry] : Timers)
            FreeTimer(Ctx, Entry);
        Timers.clear();
    }

    std::uint32_t Host::Impl::AllocateTimerId()
    {
        for (std::size_t Attempt = 0; Attempt <= Timers.size(); ++Attempt)
        {
            std::uint32_t Candidate = NextTimerId;
            if (Candidate == 0)
                Candidate = 1;
            NextTimerId = Candidate + 1;
            if (NextTimerId == 0)
                NextTimerId = 1;
            if (!Timers.contains(Candidate))
                return Candidate;
        }
        return 0;
    }

    std::uint32_t Host::Impl::SetTimer(JSContext* Ctx, JSValueConst Callback,
                                       std::chrono::milliseconds Delay, bool bRepeat,
                                       std::vector<JSValue> Args)
    {
        const std::uint32_t Id = AllocateTimerId();
        if (Id == 0)
        {
            for (JSValue Arg : Args)
                JS_FreeValue(Ctx, Arg);
            return 0;
        }
        TimerEntry Entry;
        Entry.Id = Id;
        Entry.Callback = JS_DupValue(Ctx, Callback);
        Entry.Args = std::move(Args);
        Entry.Due = std::chrono::steady_clock::now() + Delay;
        Entry.Interval = Delay;
        Entry.bRepeat = bRepeat;
        try
        {
            auto [It, bInserted] = Timers.try_emplace(Id);
            if (!bInserted)
            {
                FreeTimer(Ctx, Entry);
                return 0;
            }
            It->second = std::move(Entry);
        }
        catch (...)
        {
            FreeTimer(Ctx, Entry);
            return 0;
        }
        return Id;
    }

    std::optional<std::chrono::milliseconds> Host::Impl::NextTimerDelay() const
    {
        if (Timers.empty())
            return std::nullopt;
        auto Earliest = Timers.begin()->second.Due;
        for (const auto& [Id, Entry] : Timers)
            if (Entry.Due < Earliest)
                Earliest = Entry.Due;
        const auto Now = std::chrono::steady_clock::now();
        if (Earliest <= Now)
            return std::chrono::milliseconds(0);
        return std::chrono::ceil<std::chrono::milliseconds>(Earliest - Now);
    }

    bool Host::Impl::FireDueTimers()
    {
        if (!Context || Timers.empty())
            return false;
        const auto Now = std::chrono::steady_clock::now();
        std::vector<std::uint32_t> Due;
        for (const auto& [Id, Entry] : Timers)
            if (Entry.Due <= Now)
                Due.push_back(Id);
        std::sort(Due.begin(), Due.end(), [&](std::uint32_t Left, std::uint32_t Right)
        {
            const auto& LeftEntry = Timers.at(Left);
            const auto& RightEntry = Timers.at(Right);
            if (LeftEntry.Due != RightEntry.Due)
                return LeftEntry.Due < RightEntry.Due;
            return Left < Right;
        });

        bool bWork = false;
        for (std::uint32_t Id : Due)
        {
            auto It = Timers.find(Id);
            if (It == Timers.end())
                continue;
            TimerEntry& Entry = It->second;
            JSValue Callback = JS_DupValue(Context, Entry.Callback);
            std::vector<JSValue> Args;
            Args.reserve(Entry.Args.size());
            for (JSValue Arg : Entry.Args)
                Args.push_back(JS_DupValue(Context, Arg));
            const bool bRepeat = Entry.bRepeat;
            const auto Interval = Entry.Interval;
            if (!bRepeat)
            {
                FreeTimer(Context, Entry);
                Timers.erase(It);
            }
            else
                Entry.Due = std::chrono::steady_clock::now() + Interval;

            JSValue Result = JS_Call(Context, Callback, JS_UNDEFINED,
                                     static_cast<int>(Args.size()), Args.data());
            for (JSValue Arg : Args)
                JS_FreeValue(Context, Arg);
            JS_FreeValue(Context, Callback);
            bWork = true;
            if (JS_IsException(Result))
            {
                SetException();
                JS_FreeValue(Context, Result);
                return true;
            }
            JS_FreeValue(Context, Result);
        }
        return bWork;
    }

    void Host::Impl::InstallTimers(JSContext* Ctx)
    {
        JSValue Global = JS_GetGlobalObject(Ctx);
        JSValue OwnerValue = JS_NewBigInt64(
            Ctx, static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(this)));
        struct FEntry
        {
            const char* Name;
            int Magic;
            int Length;
        };
        static constexpr FEntry Entries[] = {
            {"setTimeout", 0, 2},
            {"clearTimeout", 2, 1},
            {"setInterval", 1, 2},
            {"clearInterval", 3, 1}};
        for (const FEntry& Entry : Entries)
        {
            JSValue Data[1] = {OwnerValue};
            JSValue Function =
                JS_NewCFunctionData(Ctx, &TimerFunction, Entry.Length, Entry.Magic, 1, Data);
            JS_SetPropertyStr(Ctx, Global, Entry.Name, Function);
        }
        JS_FreeValue(Ctx, OwnerValue);
        JS_FreeValue(Ctx, Global);
    }

    JSValue TimerFunction(JSContext* Context, JSValueConst, int ArgCount,
                          JSValueConst* Args, int Magic, JSValue* FunctionData)
    {
        std::vector<JSValue> TimerArgs;
        try
        {
            Host::Impl* Owner = OwnerFromFunctionData(Context, FunctionData);
            if (!Owner)
                return JS_UNDEFINED;
            if (Magic == 2 || Magic == 3)
            {
                if (ArgCount >= 1)
                {
                    std::uint32_t Id = 0;
                    if (JS_ToUint32(Context, &Id, Args[0]) < 0)
                        JS_FreeValue(Context, JS_GetException(Context));
                    else
                        Owner->ClearTimer(Context, Id);
                }
                return JS_UNDEFINED;
            }
            if (ArgCount < 1 || !JS_IsFunction(Context, Args[0]))
            {
                JS_ThrowTypeError(Context, "timer callback must be a function");
                return JS_EXCEPTION;
            }
            double DelayMs = 0.0;
            if (ArgCount >= 2 && JS_ToFloat64(Context, &DelayMs, Args[1]) < 0)
            {
                JS_FreeValue(Context, JS_GetException(Context));
                DelayMs = 0.0;
            }
            if (!std::isfinite(DelayMs) || DelayMs < 0.0)
                DelayMs = 0.0;
            constexpr double MaxTimerDelayMs =
                static_cast<double>(std::numeric_limits<std::int32_t>::max());
            if (DelayMs > MaxTimerDelayMs)
                DelayMs = MaxTimerDelayMs;
            TimerArgs.reserve(static_cast<std::size_t>(std::max(0, ArgCount - 2)));
            for (int Index = 2; Index < ArgCount; ++Index)
                TimerArgs.push_back(JS_DupValue(Context, Args[Index]));
            const std::uint32_t Id = Owner->SetTimer(
                Context, Args[0],
                std::chrono::milliseconds(static_cast<std::int64_t>(DelayMs)), Magic == 1,
                std::move(TimerArgs));
            return JS_NewUint32(Context, Id);
        }
        catch (...)
        {
            for (JSValue Arg : TimerArgs)
                JS_FreeValue(Context, Arg);
            return JS_ThrowInternalError(Context, "timer operation failed");
        }
    }
}
