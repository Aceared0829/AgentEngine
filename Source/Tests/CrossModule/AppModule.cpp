#include "AppModule.h"

#include <chrono>
#include <thread>

namespace AgentApp
{
    AgentEngine::FByteBuffer EchoThroughCore(AgentEngine::FByteBuffer Input)
    {
        return AgentCore::EchoCoreBytes(Input);
    }

    int SumThroughCoreAsync(std::span<const std::byte> Input)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        int Sum = 0;
        for (std::byte Value : Input)
            Sum += std::to_integer<int>(Value);
        return Sum;
    }

    AgentCore::NativeByteStore* EchoCoreStore(AgentCore::NativeByteStore* Input)
    {
        return Input;
    }

    const AgentCore::NativeByteStore* EchoReadOnlyStore(const AgentCore::NativeByteStore* Input)
    {
        return Input;
    }

    int ReadOnlyStoreSum(const AgentCore::NativeByteStore* Input)
    {
        if (!Input)
            return -1;
        int Sum = 0;
        for (std::byte Value : Input->Data.Span())
            Sum += std::to_integer<int>(Value);
        return Sum;
    }

    AgentCore::CoreOptions EchoCoreOptions(AgentCore::CoreOptions Input)
    {
        return Input;
    }

    AppConfig EchoAppConfig(AppConfig Input)
    {
        return Input;
    }

    std::variant<AgentEngine::FByteBuffer, std::string> ByteOrText(
        std::variant<AgentEngine::FByteBuffer, std::string> Input)
    {
        return Input;
    }

    int RunCoreWorker(AgentCore::ICoreWorker& Worker, int Input)
    {
        return Worker.RunCore(Input);
    }

    int InvokeCoreCallback(AgentCore::FCoreCallback Callback, int Value)
    {
        return Callback.ExecuteIfBound(Value).value_or(-1);
    }

    AgentCore::CoreMode NextMode(AgentCore::CoreMode Mode)
    {
        return Mode == AgentCore::CoreMode::Fast ? AgentCore::CoreMode::Slow : AgentCore::CoreMode::Fast;
    }

    AgentEngine::FByteBuffer NativeAppByteStore::ReadStore() const
    {
        return Store ? Store->Data : AgentEngine::FByteBuffer{};
    }

    int NativeDerivedByteStore::Extra() const
    {
        return static_cast<int>(Data.Size()) + 1;
    }

    int NativeAppWorker::RunCore(int Input)
    {
        return Input + 10;
    }

    int StoreByteCount(const AgentCore::NativeByteStore* Store)
    {
        return Store ? static_cast<int>(Store->Data.Size()) : -1;
    }

    std::vector<AgentCore::NativeByteStore*> EchoCoreStores(
        std::vector<AgentCore::NativeByteStore*> Stores)
    {
        return Stores;
    }

    int SumCoreStoreBytes(const std::vector<AgentCore::NativeByteStore*>& Stores)
    {
        int Sum = 0;
        for (const AgentCore::NativeByteStore* Store : Stores)
            if (Store)
                Sum += static_cast<int>(Store->Data.Size());
        return Sum;
    }

    int CallAppWorker(AgentCore::ICoreWorker& Worker, int Input)
    {
        return Worker.RunCore(Input);
    }
}
