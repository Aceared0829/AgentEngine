#pragma once

#include <AgentEngine/Core/Async/Cancellation.h>
#include <AgentEngine/Core/Memory/ByteBuffer.h>
#include <AgentEngine/Reflection/Annotations.h>
#include <AgentEngine/Reflection/Delegate.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <atomic>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>
#include "AgentTsFixture/Fixture.generated.h"

namespace TsFixture
{
    AGENT_ENUM(TSExport, TSName = "Mode")
    enum class NativeMode
    {
        Fast,
        Slow,
    };

    class NativeCounter;

    AGENT_STRUCT(TSExport, TSName = "Options")
    struct NativeOptions
    {
        AGENT_PROPERTY(TSExport, TSReadWrite)
        int Count{};

        int Hidden = 5;

        AGENT_PROPERTY(TSExport, TSReadOnly)
        NativeMode Mode{NativeMode::Fast};

        AGENT_PROPERTY(TSExport, TSReadWrite)
        NativeCounter* Counter{};
    };

    AGENT_STRUCT(TSExport, TSName = "Empty")
    struct NativeEmpty
    {
    };

    AGENT_STRUCT(TSExport, TSName = "Bag")
    struct NativeBag
    {
        AGENT_PROPERTY(TSExport, TSReadWrite)
        std::vector<int> Numbers;

        AGENT_PROPERTY(TSExport, TSReadWrite)
        std::optional<int> Limit;

        AGENT_PROPERTY(TSExport, TSReadWrite)
        std::map<std::string, int> Scores;
    };

    AGENT_CLASS(TSExport, TSName = "Counter")
    class NativeCounter
    {
        AGENT_GENERATED_BODY()
    public:
        AGENT_CONSTRUCTOR(TSExport)
        explicit NativeCounter(int Start = 0);

        AGENT_CONSTRUCTOR(TSExport)
        explicit NativeCounter(double Start);

        AGENT_PROPERTY(TSExport, TSReadWrite, TSName = "value")
        int Value;

        AGENT_PROPERTY(TSExport, TSReadWrite, TSName = "total")
        inline static int Total = 0;

        AGENT_PROPERTY(TSExport, TSReadWrite, TSName = "history")
        std::vector<int> History;

        AGENT_PROPERTY(TSExport, TSReadWrite, TSName = "cap")
        std::optional<int> Cap;

        inline static std::atomic<int> Destroyed{0};

        AGENT_FUNCTION(TSExport, TSName = "add")
        int Add(int Delta);

        AGENT_FUNCTION(TSExport)
        int Read() const;

        AGENT_FUNCTION(TSExport)
        static int Twice(int Input);

        AGENT_FUNCTION(TSExport)
        int AddTo(NativeCounter& Other, int Delta);

        AGENT_FUNCTION(TSExport)
        int AddOptions(const NativeOptions& Input);

        AGENT_FUNCTION(TSExport)
        int Bump(int Delta = 2);

        AGENT_FUNCTION(TSExport, TSAsync, TSName = "addAsync")
        int AddAsync(int Delta);

        AGENT_FUNCTION(TSExport, TSAsync, TSName = "twiceAsync")
        static int TwiceAsync(int Input);

        ~NativeCounter();
    };

    AGENT_CLASS(TSExport, TSName = "Other")
    class NativeOther
    {
        AGENT_GENERATED_BODY()
    public:
        AGENT_CONSTRUCTOR(TSExport)
        NativeOther() = default;
    };

    AGENT_CLASS(TSExport, TSSubclassable, TSName = "Task")
    class NativeTask
    {
        AGENT_GENERATED_BODY()
    public:
        AGENT_CONSTRUCTOR(TSExport)
        explicit NativeTask(int Seed = 1);

        AGENT_FUNCTION(TSExport, TSOverride)
        virtual int Compute(int Input);

        AGENT_FUNCTION(TSExport)
        int Execute(int Input);

        AGENT_FUNCTION(TSExport)
        virtual std::string Describe() const;

        AGENT_FUNCTION(TSExport, TSOverride, TSThreadSafe, TSName = "threadValue")
        virtual int ThreadValue(int Input);

        AGENT_FUNCTION(TSExport, TSOverride, TSThreadSafe, TSName = "threadWithCounter")
        virtual int ThreadWithCounter(NativeCounter& Counter);

        AGENT_FUNCTION(TSExport, TSOverride, TSName = "spanValue")
        virtual int SpanValue(std::span<const std::byte> Input);

        inline static std::atomic<int> Destroyed{0};
        virtual ~NativeTask();

    private:
        int Seed;
    };

    AGENT_CLASS(TSExport, TSSubclassable, TSName = "MixedTask")
    class NativeMixedTask
    {
        AGENT_GENERATED_BODY()
    public:
        AGENT_CONSTRUCTOR(TSExport)
        explicit NativeMixedTask(double Seed);

        AGENT_FUNCTION(TSExport)
        int Read() const { return Value(); }

        virtual ~NativeMixedTask() = default;

    protected:
        AGENT_CONSTRUCTOR(TSExport)
        explicit NativeMixedTask(int Seed);

        AGENT_FUNCTION(TSExport, TSOverride)
        virtual int Value() const;

    private:
        int Seed;
    };

    AGENT_CLASS(TSExport, TSSubclassable, TSName = "PureTask")
    class NativePureTask
    {
        AGENT_GENERATED_BODY()
    public:
        AGENT_FUNCTION(TSExport)
        int Read() { return Value(); }

        virtual ~NativePureTask() = default;

    protected:
        AGENT_CONSTRUCTOR(TSExport)
        NativePureTask() = default;

        AGENT_FUNCTION(TSExport, TSOverride)
        virtual int Value() = 0;
    };

    AGENT_INTERFACE(TSExport, TSName = "Worker")
    class NativeWorker
    {
    public:
        virtual ~NativeWorker() = default;

        AGENT_FUNCTION(TSExport)
        virtual int Run(int Input) = 0;

        AGENT_FUNCTION(TSExport)
        virtual std::string Label() const = 0;
    };

    AGENT_FUNCTION(TSExport)
    int CallWorker(NativeWorker& Worker, int Input);

    AGENT_STRUCT(TSExport, TSName = "VariantBag")
    struct NativeVariantBag
    {
        AGENT_PROPERTY(TSExport, TSReadWrite)
        std::variant<int, std::string> Value;

        AGENT_PROPERTY(TSExport, TSReadWrite)
        std::optional<std::variant<int, std::string>> Maybe;

        AGENT_PROPERTY(TSExport, TSReadWrite)
        std::vector<std::variant<int, std::string>> List;
    };

    AGENT_CLASS(TSExport, TSName = "VariantHolder")
    class NativeVariantHolder
    {
        AGENT_GENERATED_BODY()
    public:
        AGENT_CONSTRUCTOR(TSExport)
        NativeVariantHolder() = default;

        AGENT_PROPERTY(TSExport, TSReadWrite)
        std::variant<int, std::string> Value;

        AGENT_PROPERTY(TSExport, TSReadOnly)
        std::optional<std::variant<int, std::string>> Maybe;
    };

    AGENT_FUNCTION(TSExport)
    int CallTask(NativeTask& Task, int Input);

    AGENT_FUNCTION(TSExport)
    int CallSpan(NativeTask& Task, std::span<const std::byte> Input);

    AGENT_FUNCTION(TSExport)
    int UseTask(NativeTask& Task, const NativeOptions& Input);

    AGENT_FUNCTION(TSExport)
    int TaskDestroyedCount();

    AGENT_DELEGATE(TSExport, TSEvent)
    using FOnPing = AgentEngine::TMulticastDelegate<void(int)>;

    AGENT_DELEGATE(TSExport)
    using FOnNotify = AgentEngine::TMulticastDelegate<void(int, int)>;

    AGENT_DELEGATE(TSExport)
    using FTransform = AgentEngine::TDelegate<int(int)>;

    AGENT_DELEGATE(TSExport, TSThreadSafe)
    using FTransformThreadSafe = AgentEngine::TDelegate<int(int, int)>;

    AGENT_DELEGATE(TSExport)
    using FOnBytes = AgentEngine::TDelegate<int(std::span<const std::byte>)>;

    AGENT_CLASS(TSExport, TSName = "EventSource")
    class NativeEventSource
    {
        AGENT_GENERATED_BODY()
    public:
        AGENT_CONSTRUCTOR(TSExport)
        NativeEventSource() = default;

        AGENT_PROPERTY(TSExport, TSReadOnly, TSName = "onPing")
        FOnPing OnPing;

        AGENT_PROPERTY(TSExport, TSReadOnly, TSName = "onNotify")
        FOnNotify OnNotify;

        AGENT_PROPERTY(TSExport, TSEvent, TSName = "onNotifyEvent")
        FOnNotify OnNotifyEvent;

        AGENT_PROPERTY(TSExport, TSReadWrite, TSName = "transform")
        FTransform Transform;

        AGENT_PROPERTY(TSExport, TSReadWrite, TSName = "transformThreadSafe")
        FTransformThreadSafe TransformThreadSafe;

        AGENT_FUNCTION(TSExport, TSName = "firePing")
        void FirePing(int Value) { OnPing.Broadcast(Value); }

        AGENT_FUNCTION(TSExport, TSName = "fireNotify")
        void FireNotify(int Value) { OnNotify.Broadcast(Value, Value + 1); }

        AGENT_FUNCTION(TSExport, TSName = "fireNotifyEvent")
        void FireNotifyEvent(int Value) { OnNotifyEvent.Broadcast(Value, Value + 2); }

        AGENT_FUNCTION(TSExport, TSName = "runTransform")
        int RunTransform(int Value) { return Transform.ExecuteIfBound(Value).value_or(-1); }

        AGENT_FUNCTION(TSExport, TSName = "unbindTransformOnWorker")
        void UnbindTransformOnWorker();

        AGENT_FUNCTION(TSExport, TSName = "startPingThread")
        void StartPingThread(int Value);

        AGENT_FUNCTION(TSExport, TSName = "startPingBurst")
        void StartPingBurst(int Count);

        AGENT_FUNCTION(TSExport, TSName = "startTransformThread")
        void StartTransformThread(int Value);

        AGENT_FUNCTION(TSExport, TSName = "readTransformThreadResult")
        int ReadTransformThreadResult();

        AGENT_FUNCTION(TSExport, TSName = "startDeadlockTest")
        int StartDeadlockTest(int Value);
    };

    AGENT_FUNCTION(TSExport, TSName = "invokeTransform")
    int InvokeTransform(FTransform Filter, int Value);

    AGENT_FUNCTION(TSExport)
    int InvokeBytesCallback(FOnBytes Callback, std::span<const std::byte> Input);

    AGENT_FUNCTION(TSExport, TSAsync)
    int ComputeAsync(int Value);

    AGENT_FUNCTION(TSExport, TSAsync)
    std::expected<int, std::string> FailAsync(bool Fail);

    AGENT_FUNCTION(TSExport, TSAsync)
    int ThrowAsync();

    AGENT_FUNCTION(TSExport, TSAsync)
    void VoidAsync();

    AGENT_FUNCTION(TSExport, TSAsync, TSName = "waitTransformThread")
    int WaitTransformThread();

    AGENT_FUNCTION(TSExport, TSAsync, TSName = "waitTaskThread")
    int WaitTaskThread();

    AGENT_FUNCTION(TSExport, TSAsync)
    void WaitAsync(int Milliseconds);

    AGENT_FUNCTION(TSExport, TSName = "sleepSyncMs")
    void SleepSyncMs(int Milliseconds);

    AGENT_FUNCTION(TSExport, TSAsync)
    int SumCountersAsync(const std::vector<NativeCounter*>& Input);

    AGENT_FUNCTION(TSExport, TSName = "startTaskThread")
    void StartTaskThread(NativeTask& Task, int Input);

    AGENT_FUNCTION(TSExport, TSName = "startTaskCounterThread")
    void StartTaskCounterThread(NativeTask& Task, int Seed);

    AGENT_FUNCTION(TSExport, TSName = "joinTaskThread")
    void JoinTaskThread();

    AGENT_FUNCTION(TSExport, TSName = "readTaskThreadResult")
    int ReadTaskThreadResult();

    AGENT_FUNCTION(TSExport, TSName = "readTaskCounterThreadResult")
    int ReadTaskCounterThreadResult();

    AGENT_PROPERTY(TSExport, TSReadOnly, TSName = "answer")
    inline constexpr int GlobalAnswer = 42;

    AGENT_PROPERTY(TSExport, TSReadWrite, TSName = "counter")
    inline int GlobalCounter = 1;

    AGENT_FUNCTION(TSExport, TSName = "sum")
    int Sum(int Left, const int& Right);

    AGENT_FUNCTION(TSExport)
    int SumNine(int A, int B, int C, int D, int E, int F, int G, int H, int I);

    AGENT_FUNCTION(TSExport)
    int Constant(int Value = 9);

    AGENT_FUNCTION(TSExport, TSName = "greet")
    std::expected<std::string, std::string> Greet(const std::string& Name, int Times = 2);

    AGENT_FUNCTION(TSExport)
    NativeOptions Echo(NativeOptions Input);

    AGENT_FUNCTION(TSExport)
    NativeMode Next(NativeMode Mode);

    AGENT_FUNCTION(TSExport)
    NativeCounter* BorrowedCounter();

    AGENT_FUNCTION(TSExport)
    const NativeCounter* ReadOnlyCounter();

    AGENT_FUNCTION(TSExport)
    bool SameCounter(NativeCounter* Left, NativeCounter* Right);

    AGENT_FUNCTION(TSExport)
    std::uint64_t Wide(std::uint64_t Value);

    AGENT_FUNCTION(TSExport)
    unsigned char Byte(unsigned char Value);

    AGENT_FUNCTION(TSExport)
    double Number(double Value);

    AGENT_FUNCTION(TSExport)
    long double LongNumber(long double Value);

    AGENT_FUNCTION(TSExport)
    long double LargeNumber();

    AGENT_FUNCTION(TSExport)
    bool LongDoubleWider();

    AGENT_FUNCTION(TSExport)
    long double NotANumber();

    AGENT_FUNCTION(TSExport, TSName = "addressRef")
    std::uintptr_t Address(const NativeCounter& Value);

    AGENT_FUNCTION(TSExport, TSName = "addressPtr")
    std::uintptr_t Address(NativeCounter* Value);

    AGENT_FUNCTION(TSExport)
    int OptionHidden(const NativeOptions& Input);

    AGENT_FUNCTION(TSExport)
    std::uintptr_t OptionCounter(const NativeOptions& Input);

    AGENT_FUNCTION(TSExport)
    NativeMode NamespaceMode();

    AGENT_FUNCTION(TSExport)
    NativeBag EchoBag(NativeBag Input);

    AGENT_FUNCTION(TSExport)
    int EmptyStructId(NativeEmpty Input);

    AGENT_FUNCTION(TSExport)
    int SumBytesThenOptions(std::span<const std::byte> Input, NativeOptions Options);

    AGENT_FUNCTION(TSExport)
    std::variant<NativeOptions, int> OptionsOrNumber(std::variant<NativeOptions, int> Input);

    AGENT_FUNCTION(TSExport)
    std::vector<int> DoubleAll(std::vector<int> Values);

    AGENT_FUNCTION(TSExport)
    std::vector<std::string> RepeatNames(const std::vector<std::string>& Names, int Times);

    AGENT_FUNCTION(TSExport)
    std::array<int, 3> Triple(const std::array<int, 3>& Values);

    AGENT_FUNCTION(TSExport)
    std::map<std::string, int> CountWords(const std::map<std::string, int>& Input);

    AGENT_FUNCTION(TSExport)
    std::unordered_map<std::string, int> MapEcho(const std::unordered_map<std::string, int>& Input);

    AGENT_FUNCTION(TSExport)
    std::set<int> Unique(const std::set<int>& Input);

    AGENT_FUNCTION(TSExport)
    std::unordered_set<int> SetEcho(const std::unordered_set<int>& Input);

    AGENT_FUNCTION(TSExport)
    std::vector<std::vector<int>> Nested(std::vector<std::vector<int>> Input);

    AGENT_FUNCTION(TSExport)
    std::vector<NativeCounter*> Counters(const std::vector<NativeCounter*>& Input);

    AGENT_FUNCTION(TSExport)
    std::optional<int> MaybeAdd(std::optional<int> Value, int Delta);

    AGENT_FUNCTION(TSExport)
    std::optional<std::string> MaybeName(bool Present);

    AGENT_FUNCTION(TSExport)
    std::optional<std::vector<int>> MaybeList(std::optional<std::vector<int>> Input);

    AGENT_FUNCTION(TSExport)
    std::optional<NativeCounter*> MaybeCounter(bool Present);

    AGENT_FUNCTION(TSExport)
    std::unique_ptr<NativeCounter> MakeCounter(int Start);

    AGENT_FUNCTION(TSExport)
    std::unique_ptr<NativeCounter> MakeNullCounter();

    AGENT_FUNCTION(TSExport)
    std::expected<std::unique_ptr<NativeCounter>, std::string> TryCounter(int Start);

    AGENT_FUNCTION(TSExport)
    int DestroyedCount();

    AGENT_FUNCTION(TSExport)
    std::variant<int, std::string> EchoVariant(std::variant<int, std::string> Input);

    AGENT_FUNCTION(TSExport)
    std::variant<std::monostate, int, std::string> EchoMaybeVariant(
        std::variant<std::monostate, int, std::string> Input);

    AGENT_FUNCTION(TSExport)
    std::variant<NativeCounter*, int> CounterOrNumber(std::variant<NativeCounter*, int> Input);

    AGENT_FUNCTION(TSExport)
    std::optional<std::variant<int, std::string>> EchoOptionalVariant(
        std::optional<std::variant<int, std::string>> Input);

    AGENT_FUNCTION(TSExport)
    std::vector<std::variant<int, std::string>> EchoVariantList(
        std::vector<std::variant<int, std::string>> Input);

    AGENT_FUNCTION(TSExport)
    NativeVariantBag EchoVariantBag(NativeVariantBag Input);

    AGENT_FUNCTION(TSExport)
    AgentEngine::FByteBuffer EchoBytes(AgentEngine::FByteBuffer Input);

    AGENT_FUNCTION(TSExport)
    std::vector<std::byte> EchoByteVector(std::vector<std::byte> Input);

    AGENT_FUNCTION(TSExport)
    int SumBytes(std::span<const std::byte> Input);

    AGENT_FUNCTION(TSExport, TSAsync)
    int SumBytesAsync(std::span<const std::byte> Input, int DelayMs);

    AGENT_FUNCTION(TSExport)
    std::vector<unsigned char> EchoNumericBytes(std::vector<unsigned char> Input);

    AGENT_PROPERTY(TSExport, TSReadWrite)
    inline std::variant<int, std::string> GlobalVariant = 7;

    AGENT_DELEGATE(TSExport)
    using FOnCancelProgress = AgentEngine::TMulticastDelegate<void(std::int64_t)>;

    AGENT_FUNCTION(TSExport)
    int CancelEntryCount();

    AGENT_FUNCTION(TSExport)
    void ResetCancelEntries();

    AGENT_FUNCTION(TSExport, TSAsync)
    int WaitForCancel(AgentEngine::FCancellationToken Token = {});

    AGENT_FUNCTION(TSExport, TSAsync)
    int RunWithProgress(FOnCancelProgress Progress, AgentEngine::FCancellationToken Token = {});
}

AGENT_FUNCTION(TSExport, TSName = "GlobalMode")
inline TsFixture::NativeMode GlobalMode() { return TsFixture::NativeMode::Fast; }
