#include "Fixture.h"

#include <chrono>
#include <limits>
#include <cmath>
#include <thread>

namespace TsFixture
{
    NativeCounter::NativeCounter(int Start) : Value(Start) {}
    NativeCounter::NativeCounter(double Start) : Value(1000 + static_cast<int>(Start)) {}
    NativeCounter::~NativeCounter() { Destroyed.fetch_add(1, std::memory_order_relaxed); }

    int NativeCounter::Add(int Delta)
    {
        Value += Delta;
        return Value;
    }

    int NativeCounter::Read() const { return Value; }
    int NativeCounter::Twice(int Input) { return Input * 2; }

    int NativeCounter::AddTo(NativeCounter& Other, int Delta)
    {
        Other.Value += Delta;
        return Other.Value;
    }

    int NativeCounter::AddOptions(const NativeOptions& Input)
    {
        return Value + Input.Count;
    }

    int NativeCounter::Bump(int Delta)
    {
        Value += Delta;
        return Value;
    }

    int NativeCounter::AddAsync(int Delta)
    {
        return Add(Delta);
    }

    int NativeCounter::TwiceAsync(int Input)
    {
        return Input * 2;
    }

    NativeTask::NativeTask(int Start) : Seed(Start) {}
    NativeTask::~NativeTask() { Destroyed.fetch_add(1, std::memory_order_relaxed); }
    int NativeTask::Compute(int Input) { return Seed + Input * 2; }
    int NativeTask::Execute(int Input) { return Compute(Input) + 100; }
    std::string NativeTask::Describe() const { return "native"; }
    int NativeTask::ThreadValue(int Input) { return Seed + Input; }
    int NativeTask::ThreadWithCounter(NativeCounter& Counter) { return Counter.Read() + 1; }
    int NativeTask::SpanValue(std::span<const std::byte> Input)
    {
        int Sum = 0;
        for (std::byte Value : Input)
            Sum += std::to_integer<int>(Value);
        return Seed + Sum;
    }
    int CallTask(NativeTask& Task, int Input) { return Task.Compute(Input); }
    int CallSpan(NativeTask& Task, std::span<const std::byte> Input) { return Task.SpanValue(Input); }
    int UseTask(NativeTask& Task, const NativeOptions& Input) { return Task.Compute(Input.Count); }
    int TaskDestroyedCount() { return NativeTask::Destroyed.load(std::memory_order_relaxed); }

    NativeMixedTask::NativeMixedTask(double Start) : Seed(static_cast<int>(Start)) {}
    NativeMixedTask::NativeMixedTask(int Start) : Seed(Start) {}
    int NativeMixedTask::Value() const { return Seed; }

    namespace
    {
        NativeCounter Borrowed{7};
    }

    int Sum(int Left, const int& Right) { return Left + Right; }
    int SumNine(int A, int B, int C, int D, int E, int F, int G, int H, int I)
    {
        return A + B + C + D + E + F + G + H + I;
    }
    int Constant(int Value) { return Value; }

    std::expected<std::string, std::string> Greet(const std::string& Name, int Times)
    {
        if (Name == "fail")
            return std::unexpected("greeting failed");
        if (Times < 0)
            return std::unexpected("negative repetitions");
        std::string Result;
        for (int Index = 0; Index < Times; ++Index)
            Result += Name;
        return Result;
    }

    NativeOptions Echo(NativeOptions Input) { return Input; }
    NativeMode Next(NativeMode Mode) { return Mode == NativeMode::Fast ? NativeMode::Slow : NativeMode::Fast; }
    NativeCounter* BorrowedCounter() { return &Borrowed; }
    const NativeCounter* ReadOnlyCounter() { return &Borrowed; }
    bool SameCounter(NativeCounter* Left, NativeCounter* Right) { return Left == Right; }
    std::uint64_t Wide(std::uint64_t Value) { return Value; }
    unsigned char Byte(unsigned char Value) { return Value; }
    double Number(double Value) { return Value; }
    long double LongNumber(long double Value) { return Value; }
    long double LargeNumber() { return std::numeric_limits<long double>::max(); }
    bool LongDoubleWider() { return std::numeric_limits<long double>::max_exponent >
                                     std::numeric_limits<double>::max_exponent; }
    long double NotANumber() { return std::numeric_limits<long double>::quiet_NaN(); }
    std::uintptr_t Address(const NativeCounter& Value) { return reinterpret_cast<std::uintptr_t>(&Value); }
    std::uintptr_t Address(NativeCounter* Value) { return reinterpret_cast<std::uintptr_t>(Value); }
    int OptionHidden(const NativeOptions& Input) { return Input.Hidden; }
    std::uintptr_t OptionCounter(const NativeOptions& Input) { return reinterpret_cast<std::uintptr_t>(Input.Counter); }
    NativeMode NamespaceMode() { return NativeMode::Fast; }

    NativeBag EchoBag(NativeBag Input) { return Input; }

    int EmptyStructId(NativeEmpty) { return 1; }

    int SumBytesThenOptions(std::span<const std::byte> Input, NativeOptions Options)
    {
        int Sum = 0;
        for (std::byte Value : Input)
            Sum += std::to_integer<int>(Value);
        return Sum + Options.Count;
    }

    std::variant<NativeOptions, int> OptionsOrNumber(std::variant<NativeOptions, int> Input)
    {
        return Input;
    }

    std::vector<int> DoubleAll(std::vector<int> Values)
    {
        for (int& Value : Values)
            Value *= 2;
        return Values;
    }

    std::vector<std::string> RepeatNames(const std::vector<std::string>& Names, int Times)
    {
        std::vector<std::string> Result;
        for (const std::string& Name : Names)
            for (int Index = 0; Index < Times; ++Index)
                Result.push_back(Name);
        return Result;
    }

    std::array<int, 3> Triple(const std::array<int, 3>& Values)
    {
        return {Values[0] * 3, Values[1] * 3, Values[2] * 3};
    }

    std::map<std::string, int> CountWords(const std::map<std::string, int>& Input)
    {
        std::map<std::string, int> Result;
        for (const auto& [Key, Value] : Input)
            Result[Key] = Value + 1;
        return Result;
    }

    std::unordered_map<std::string, int> MapEcho(const std::unordered_map<std::string, int>& Input)
    {
        return Input;
    }

    std::set<int> Unique(const std::set<int>& Input)
    {
        return Input;
    }

    std::unordered_set<int> SetEcho(const std::unordered_set<int>& Input)
    {
        return Input;
    }

    std::vector<std::vector<int>> Nested(std::vector<std::vector<int>> Input)
    {
        for (auto& Inner : Input)
            for (int& Value : Inner)
                Value += 1;
        return Input;
    }

    std::vector<NativeCounter*> Counters(const std::vector<NativeCounter*>& Input)
    {
        return Input;
    }

    std::optional<int> MaybeAdd(std::optional<int> Value, int Delta)
    {
        if (!Value)
            return std::nullopt;
        return *Value + Delta;
    }

    std::optional<std::string> MaybeName(bool Present)
    {
        if (!Present)
            return std::nullopt;
        return std::string("named");
    }

    std::optional<std::vector<int>> MaybeList(std::optional<std::vector<int>> Input)
    {
        return Input;
    }

    std::optional<NativeCounter*> MaybeCounter(bool Present)
    {
        return Present ? std::optional<NativeCounter*>(&Borrowed) : std::nullopt;
    }

    std::unique_ptr<NativeCounter> MakeCounter(int Start)
    {
        return std::make_unique<NativeCounter>(Start);
    }

    std::unique_ptr<NativeCounter> MakeNullCounter()
    {
        return {};
    }

    std::expected<std::unique_ptr<NativeCounter>, std::string> TryCounter(int Start)
    {
        if (Start < 0)
            return std::unexpected("negative counter");
        return std::make_unique<NativeCounter>(Start);
    }

    int InvokeTransform(FTransform Filter, int Value)
    {
        return Filter.ExecuteIfBound(Value).value_or(-1);
    }

    int InvokeBytesCallback(FOnBytes Callback, std::span<const std::byte> Input)
    {
        return Callback.ExecuteIfBound(Input).value_or(-1);
    }

    int ComputeAsync(int Value)
    {
        return Value * 2;
    }

    std::expected<int, std::string> FailAsync(bool Fail)
    {
        if (Fail)
            return std::unexpected("async failure");
        return 42;
    }

    int ThrowAsync()
    {
        throw std::runtime_error("async exception");
    }

    void VoidAsync() {}

    namespace
    {
        std::atomic<int> TransformThreadResult{0};
        std::atomic<int> TaskThreadResult{0};
        std::atomic<int> TaskCounterThreadResult{0};
        std::jthread ActiveTaskThread;
    }

    void NativeEventSource::UnbindTransformOnWorker()
    {
        std::thread Worker([this]() { Transform.Unbind(); });
        Worker.join();
    }

    void NativeEventSource::StartPingThread(int Value)
    {
        std::thread Worker([this, Value]() { OnPing.Broadcast(Value); });
        Worker.join();
    }

    void NativeEventSource::StartPingBurst(int Count)
    {
        std::thread Worker([this, Count]()
        {
            for (int Index = 0; Index < Count; ++Index)
                OnPing.Broadcast(Index);
        });
        Worker.join();
    }

    void NativeEventSource::StartTransformThread(int Value)
    {
        TransformThreadResult.store(0, std::memory_order_relaxed);
        std::thread([this, Value]()
        {
            TransformThreadResult.store(TransformThreadSafe.ExecuteIfBound(Value, 1).value_or(-1),
                                        std::memory_order_relaxed);
        }).detach();
    }

    int NativeEventSource::ReadTransformThreadResult()
    {
        return TransformThreadResult.load(std::memory_order_relaxed);
    }

    int NativeEventSource::StartDeadlockTest(int Value)
    {
        int Result = 0;
        std::thread Worker([this, Value, &Result]()
        {
            try
            {
                Result = TransformThreadSafe.ExecuteIfBound(Value, 1).value_or(-1);
            }
            catch (const std::exception&)
            {
                Result = 1;
            }
            catch (...)
            {
                Result = 2;
            }
        });
        Worker.join();
        return Result;
    }

    void StartTaskThread(NativeTask& Task, int Input)
    {
        if (ActiveTaskThread.joinable())
            ActiveTaskThread.join();
        TaskThreadResult.store(0, std::memory_order_relaxed);
        ActiveTaskThread = std::jthread([&Task, Input]()
        {
            try
            {
                TaskThreadResult.store(Task.ThreadValue(Input), std::memory_order_relaxed);
            }
            catch (const std::exception&)
            {
                TaskThreadResult.store(-999, std::memory_order_relaxed);
            }
        });
    }

    void StartTaskCounterThread(NativeTask& Task, int Seed)
    {
        if (ActiveTaskThread.joinable())
            ActiveTaskThread.join();
        TaskCounterThreadResult.store(0, std::memory_order_relaxed);
        ActiveTaskThread = std::jthread([&Task, Seed]()
        {
            try
            {
                NativeCounter LocalCounter(Seed);
                TaskCounterThreadResult.store(Task.ThreadWithCounter(LocalCounter),
                                              std::memory_order_relaxed);
            }
            catch (const std::exception&)
            {
                TaskCounterThreadResult.store(-999, std::memory_order_relaxed);
            }
        });
    }

    int ReadTaskCounterThreadResult()
    {
        return TaskCounterThreadResult.load(std::memory_order_relaxed);
    }

    void JoinTaskThread()
    {
        if (ActiveTaskThread.joinable())
            ActiveTaskThread.join();
    }

    int ReadTaskThreadResult()
    {
        return TaskThreadResult.load(std::memory_order_relaxed);
    }

    namespace
    {
        int WaitForResult(const std::atomic<int>& Value)
        {
            const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (std::chrono::steady_clock::now() < Deadline)
            {
                const int Current = Value.load(std::memory_order_relaxed);
                if (Current != 0)
                    return Current;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            return Value.load(std::memory_order_relaxed);
        }
    }

    int WaitTransformThread()
    {
        return WaitForResult(TransformThreadResult);
    }

    int WaitTaskThread()
    {
        const int Result = WaitForResult(TaskThreadResult);
        JoinTaskThread();
        return Result;
    }

    void WaitAsync(int Milliseconds)
    {
        if (Milliseconds > 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(Milliseconds));
    }

    void SleepSyncMs(int Milliseconds)
    {
        if (Milliseconds > 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(Milliseconds));
    }

    int SumCountersAsync(const std::vector<NativeCounter*>& Input)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        int Sum = 0;
        for (NativeCounter* Counter : Input)
            if (Counter)
                Sum += Counter->Read();
        return Sum;
    }

    int DestroyedCount()
    {
        return NativeCounter::Destroyed.load(std::memory_order_relaxed);
    }

    int CallWorker(NativeWorker& Worker, int Input)
    {
        return Worker.Run(Input);
    }

    std::variant<int, std::string> EchoVariant(std::variant<int, std::string> Input)
    {
        return Input;
    }

    std::variant<std::monostate, int, std::string> EchoMaybeVariant(
        std::variant<std::monostate, int, std::string> Input)
    {
        return Input;
    }

    std::variant<NativeCounter*, int> CounterOrNumber(std::variant<NativeCounter*, int> Input)
    {
        return Input;
    }

    std::optional<std::variant<int, std::string>> EchoOptionalVariant(
        std::optional<std::variant<int, std::string>> Input)
    {
        return Input;
    }

    std::vector<std::variant<int, std::string>> EchoVariantList(
        std::vector<std::variant<int, std::string>> Input)
    {
        return Input;
    }

    NativeVariantBag EchoVariantBag(NativeVariantBag Input)
    {
        return Input;
    }

    AgentEngine::FByteBuffer EchoBytes(AgentEngine::FByteBuffer Input)
    {
        return Input;
    }

    std::vector<std::byte> EchoByteVector(std::vector<std::byte> Input)
    {
        return Input;
    }

    int SumBytes(std::span<const std::byte> Input)
    {
        int Result = 0;
        for (std::byte Value : Input)
            Result += std::to_integer<int>(Value);
        return Result;
    }

    int SumBytesAsync(std::span<const std::byte> Input, int DelayMs)
    {
        if (DelayMs > 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(DelayMs));
        return SumBytes(Input);
    }

    std::vector<unsigned char> EchoNumericBytes(std::vector<unsigned char> Input)
    {
        return Input;
    }

    namespace
    {
        std::atomic<int> CancelEntries{0};
    }

    int CancelEntryCount()
    {
        return CancelEntries.load(std::memory_order_relaxed);
    }

    void ResetCancelEntries()
    {
        CancelEntries.store(0, std::memory_order_relaxed);
    }

    int WaitForCancel(AgentEngine::FCancellationToken Token)
    {
        CancelEntries.fetch_add(1, std::memory_order_relaxed);
        for (int Step = 0; Step < 400; ++Step)
        {
            if (Token.IsCancelled())
                return Step;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return -1;
    }

    int RunWithProgress(FOnCancelProgress Progress, AgentEngine::FCancellationToken Token)
    {
        CancelEntries.fetch_add(1, std::memory_order_relaxed);
        int Sent = 0;
        for (int Step = 0; Step < 400; ++Step)
        {
            if (Token.IsCancelled())
                return Sent;
            Progress.Broadcast(static_cast<std::int64_t>(Sent));
            ++Sent;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return Sent;
    }
}
