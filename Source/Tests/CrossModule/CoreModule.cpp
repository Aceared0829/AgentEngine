#include "CoreModule.h"

#include <chrono>
#include <thread>

namespace AgentCore
{
    bool NativeCancellationSource::IsCancelled() const
    {
        return Source.IsCancelled();
    }

    void NativeCancellationSource::Cancel()
    {
        Source.Cancel();
    }

    bool NativeCancellationSource::TokenCancelled() const
    {
        return Token.IsCancelled();
    }

    AgentEngine::FByteBuffer NativeByteStore::Echo(AgentEngine::FByteBuffer Input) const
    {
        return Input;
    }

    int NativeByteStore::SumAsync(AgentEngine::FByteBuffer Input)
    {
        int Sum = 0;
        for (std::byte Value : Input.Span())
            Sum += std::to_integer<int>(Value);
        return Sum + static_cast<int>(Data.Size());
    }

    std::vector<AgentEngine::FByteBuffer> NativeByteStore::Split(AgentEngine::FByteBuffer Input) const
    {
        std::vector<AgentEngine::FByteBuffer> Result;
        for (std::byte Value : Input.Span())
            Result.emplace_back(AgentEngine::FByteBuffer{std::span<const std::byte>(&Value, 1)});
        return Result;
    }

    AgentEngine::FByteBuffer EchoCoreBytes(AgentEngine::FByteBuffer Input)
    {
        return Input;
    }

    int SumCoreBytesAsync(AgentEngine::FByteBuffer Input)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        int Sum = 0;
        for (std::byte Value : Input.Span())
            Sum += std::to_integer<int>(Value);
        return Sum;
    }

    std::variant<int, std::string> CoreVariant(std::variant<int, std::string> Input)
    {
        return Input;
    }

    std::vector<AgentEngine::FByteBuffer> CoreByteList(
        std::vector<AgentEngine::FByteBuffer> Input)
    {
        return Input;
    }

    int InvokeCoreCallback(FCoreCallback Callback, int Value)
    {
        return Callback.ExecuteIfBound(Value).value_or(-1);
    }

    int CallCoreWorker(ICoreWorker& Worker, int Input)
    {
        return Worker.RunCore(Input);
    }

    CoreOptions EchoCoreOptions(CoreOptions Input)
    {
        return Input;
    }

    CoreConfig EchoCoreConfig(CoreConfig Input)
    {
        return Input;
    }

    CoreMode NextCoreMode(CoreMode Mode)
    {
        return Mode == CoreMode::Fast ? CoreMode::Slow : CoreMode::Fast;
    }

    const NativeByteStore* AsReadOnlyStore(const NativeByteStore& Store)
    {
        return &Store;
    }
}
