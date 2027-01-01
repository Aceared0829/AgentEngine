#pragma once

#include "CoreModule.h"

#include <AgentEngine/Core/Memory/ByteBuffer.h>
#include <AgentEngine/Reflection/Annotations.h>

#include <span>
#include <string>
#include <variant>
#include <vector>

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

    AGENT_STRUCT(TSExport, TSName = "Config")
    struct AppConfig
    {
        AGENT_PROPERTY(TSExport, TSReadWrite)
        int Value{};
    };

    AGENT_FUNCTION(TSExport)
    AppConfig EchoAppConfig(AppConfig Input);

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

    AGENT_CLASS(TSExport, TSName = "DerivedByteStore")
    class NativeDerivedByteStore : public AgentCore::NativeByteStore
    {
        AGENT_GENERATED_BODY()
    public:
        AGENT_CONSTRUCTOR(TSExport)
        NativeDerivedByteStore() = default;

        AGENT_FUNCTION(TSExport)
        int Extra() const;
    };

    AGENT_CLASS(TSExport, TSName = "AppWorker")
    class NativeAppWorker : public AgentCore::ICoreWorker
    {
        AGENT_GENERATED_BODY()
    public:
        AGENT_CONSTRUCTOR(TSExport)
        NativeAppWorker() = default;

        AGENT_FUNCTION(TSExport)
        int RunCore(int Input) override;
    };

    AGENT_FUNCTION(TSExport)
    int StoreByteCount(const AgentCore::NativeByteStore* Store);

    AGENT_FUNCTION(TSExport)
    std::vector<AgentCore::NativeByteStore*> EchoCoreStores(
        std::vector<AgentCore::NativeByteStore*> Stores);

    AGENT_FUNCTION(TSExport)
    int SumCoreStoreBytes(const std::vector<AgentCore::NativeByteStore*>& Stores);

    AGENT_FUNCTION(TSExport)
    int CallAppWorker(AgentCore::ICoreWorker& Worker, int Input);
}
