#pragma once

#include <AgentEngine/Core/Async/Cancellation.h>
#include <AgentEngine/Core/Memory/ByteBuffer.h>
#include <AgentEngine/Reflection/Annotations.h>
#include <AgentEngine/Reflection/Delegate.h>

#include <cstddef>
#include <string>
#include <variant>
#include <vector>

#include "AgentCoreModule/CoreModule.generated.h"

namespace AgentCore
{
    AGENT_CLASS(TSExport, TSName = "CancellationSource")
    class NativeCancellationSource
    {
        AGENT_GENERATED_BODY()
    public:
        AGENT_CONSTRUCTOR(TSExport)
        NativeCancellationSource() = default;

        AGENT_FUNCTION(TSExport)
        bool IsCancelled() const;

        AGENT_FUNCTION(TSExport)
        void Cancel();

        AGENT_FUNCTION(TSExport)
        bool TokenCancelled() const;

    private:
        AgentEngine::FCancellationSource Source;
        AgentEngine::FCancellationToken Token = Source.Token();
    };

    AGENT_CLASS(TSExport, TSName = "ByteStore")
    class NativeByteStore
    {
        AGENT_GENERATED_BODY()
    public:
        AGENT_CONSTRUCTOR(TSExport)
        NativeByteStore() = default;

        AGENT_PROPERTY(TSExport, TSReadWrite)
        AgentEngine::FByteBuffer Data;

        AGENT_FUNCTION(TSExport)
        AgentEngine::FByteBuffer Echo(AgentEngine::FByteBuffer Input) const;

        AGENT_FUNCTION(TSExport, TSAsync)
        int SumAsync(AgentEngine::FByteBuffer Input);

        AGENT_FUNCTION(TSExport)
        std::vector<AgentEngine::FByteBuffer> Split(AgentEngine::FByteBuffer Input) const;
    };

    AGENT_INTERFACE(TSExport, TSName = "Worker")
    class ICoreWorker
    {
    public:
        virtual ~ICoreWorker() = default;

        AGENT_FUNCTION(TSExport)
        virtual int RunCore(int Input) = 0;
    };

    AGENT_INTERFACE(TSExport, TSName = "ParameterizedWorker")
    class IParameterizedWorker
    {
        AGENT_GENERATED_BODY()
    protected:
        AGENT_CONSTRUCTOR(TSExport)
        explicit IParameterizedWorker(int) {}

    public:
        virtual ~IParameterizedWorker() = default;

        AGENT_FUNCTION(TSExport)
        virtual int RunParameterized(int Input) = 0;
    };

    AGENT_ENUM(TSExport, TSName = "Mode")
    enum class CoreMode
    {
        Fast,
        Slow,
    };

    AGENT_STRUCT(TSExport, TSName = "Options")
    struct CoreOptions
    {
        AGENT_PROPERTY(TSExport, TSReadWrite)
        int Count{};

        AGENT_PROPERTY(TSExport, TSReadWrite)
        AgentEngine::FByteBuffer Data;
    };

    AGENT_STRUCT(TSExport, TSName = "Config")
    struct CoreConfig
    {
        AGENT_PROPERTY(TSExport, TSReadWrite)
        int Value{};
    };

    AGENT_DELEGATE(TSExport)
    using FCoreCallback = AgentEngine::TDelegate<int(int)>;

    AGENT_FUNCTION(TSExport)
    AgentEngine::FByteBuffer EchoCoreBytes(AgentEngine::FByteBuffer Input);

    AGENT_FUNCTION(TSExport, TSAsync)
    int SumCoreBytesAsync(AgentEngine::FByteBuffer Input);

    AGENT_FUNCTION(TSExport)
    std::variant<int, std::string> CoreVariant(std::variant<int, std::string> Input);

    AGENT_FUNCTION(TSExport)
    std::vector<AgentEngine::FByteBuffer> CoreByteList(
        std::vector<AgentEngine::FByteBuffer> Input);

    AGENT_FUNCTION(TSExport)
    int InvokeCoreCallback(FCoreCallback Callback, int Value);

    AGENT_FUNCTION(TSExport)
    int CallCoreWorker(ICoreWorker& Worker, int Input);

    AGENT_FUNCTION(TSExport)
    CoreOptions EchoCoreOptions(CoreOptions Input);

    AGENT_FUNCTION(TSExport)
    CoreConfig EchoCoreConfig(CoreConfig Input);

    AGENT_FUNCTION(TSExport)
    CoreMode NextCoreMode(CoreMode Mode);

    AGENT_FUNCTION(TSExport)
    const NativeByteStore* AsReadOnlyStore(const NativeByteStore& Store);
}
