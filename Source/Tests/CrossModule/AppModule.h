#pragma once

#include "CoreModule.h"

#include <AgentEngine/Core/Memory/ByteBuffer.h>
#include <AgentEngine/Reflection/Annotations.h>

#include <span>
#include <string>
#include <variant>

#include "AgentAppModule/AppModule.generated.h"

namespace AgentApp
{
    AGENT_FUNCTION(TSExport)
    AgentEngine::FByteBuffer EchoThroughCore(AgentEngine::FByteBuffer Input);

    AGENT_FUNCTION(TSExport, TSAsync)
    int SumThroughCoreAsync(std::span<const std::byte> Input);

    AGENT_FUNCTION(TSExport)
    AgentCore::NativeByteStore* EchoCoreStore(AgentCore::NativeByteStore* Input);

    AGENT_FUNCTION(TSExport)
    const AgentCore::NativeByteStore* EchoReadOnlyStore(const AgentCore::NativeByteStore* Input);

    AGENT_FUNCTION(TSExport)
    int ReadOnlyStoreSum(const AgentCore::NativeByteStore* Input);

    AGENT_FUNCTION(TSExport)
    AgentCore::CoreOptions EchoCoreOptions(AgentCore::CoreOptions Input);

    AGENT_FUNCTION(TSExport)
    std::variant<AgentEngine::FByteBuffer, std::string> ByteOrText(
        std::variant<AgentEngine::FByteBuffer, std::string> Input);

    AGENT_FUNCTION(TSExport)
    int RunCoreWorker(AgentCore::ICoreWorker& Worker, int Input);

    AGENT_FUNCTION(TSExport)
    int InvokeCoreCallback(AgentCore::FCoreCallback Callback, int Value);

    AGENT_FUNCTION(TSExport)
    AgentCore::CoreMode NextMode(AgentCore::CoreMode Mode);

    AGENT_CLASS(TSExport, TSName = "AppByteStore")
    class NativeAppByteStore
    {
        AGENT_GENERATED_BODY()
    public:
        AGENT_CONSTRUCTOR(TSExport)
        NativeAppByteStore() = default;

        AGENT_PROPERTY(TSExport, TSReadWrite)
        AgentCore::NativeByteStore* Store{};

        AGENT_FUNCTION(TSExport)
        AgentEngine::FByteBuffer ReadStore() const;
    };
}
