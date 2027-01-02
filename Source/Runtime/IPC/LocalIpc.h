#pragma once

#include <AgentEngine/Core/Serialization/Json.h>
#include <AgentEngine/Protocol/CommandExecutor.h>

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace AgentEngine
{
    enum class ELocalIpcError
    {
        EndpointAlreadyInUse,
        Unavailable,
        Timeout,
        Protocol,
        Io,
        AmbiguousInstance,
        NotFound,
        PathTooLong,
        Permission,
        FrameTooLarge,
    };

    struct FLocalIpcError
    {
        ELocalIpcError Code = ELocalIpcError::Io;
        std::string Message;
    };

    /**
     * 处理一条已拆帧的 JSON-RPC 文本，返回可选响应文本（不要带裸换行）。
     * nullopt 表示不回复。Handler 运行期间禁止调用所属服务器的 Stop，否则会死锁。
     */
    using FLocalIpcHandler = std::function<std::optional<std::string>(std::string_view Message)>;

    struct FLocalIpcServerOptions
    {
        std::string InstanceName;
        /** 绝对路径。为空时使用运行目录下的 `<InstanceName>.sock`。 */
        std::optional<std::string> SocketPath;
        FLocalIpcHandler Handler;
        /** 未注入 Executor 时，用互斥锁串行执行 Handler。默认 true。 */
        bool bSerializeCommands = true;
        std::optional<FCommandExecutor> Executor;
        /**
         * 覆盖默认运行目录（`$XDG_RUNTIME_DIR/agentengine`，否则 `/tmp/agentengine-<uid>`）。
         * 测试应注入临时目录，避免写入用户真实运行时目录。
         */
        std::optional<std::filesystem::path> RuntimeDirectory;
    };

    /** 移动独占的本地 JSON-RPC 服务端。析构会 Stop，并排空已接受连接上的活动请求。 */
    class FLocalIpcServer
    {
    public:
        FLocalIpcServer(FLocalIpcServer&& Other) noexcept;
        FLocalIpcServer& operator=(FLocalIpcServer&& Other) noexcept;
        ~FLocalIpcServer();

        FLocalIpcServer(const FLocalIpcServer&) = delete;
        FLocalIpcServer& operator=(const FLocalIpcServer&) = delete;

        /**
         * 唤醒 accept 循环并等待已接受连接上的活动请求结束。
         * Handler 运行期间禁止调用；Stop 会等待该 Handler 返回。
         */
        void Stop() noexcept;

        [[nodiscard]] const std::string& SocketPath() const noexcept;
        [[nodiscard]] const std::string& InstanceName() const noexcept;
        [[nodiscard]] const std::filesystem::path& MetadataPath() const noexcept;

        [[nodiscard]] static std::expected<FLocalIpcServer, FLocalIpcError> Start(FLocalIpcServerOptions Options);

    private:
        struct FImpl;
        explicit FLocalIpcServer(std::unique_ptr<FImpl> InImpl) noexcept;
        std::unique_ptr<FImpl> Impl;
    };

    /** 连接到一个本地服务端。单连接不是线程安全的；超时后连接会被关闭。 */
    class FLocalIpcClient
    {
    public:
        FLocalIpcClient(FLocalIpcClient&& Other) noexcept;
        FLocalIpcClient& operator=(FLocalIpcClient&& Other) noexcept;
        ~FLocalIpcClient();

        FLocalIpcClient(const FLocalIpcClient&) = delete;
        FLocalIpcClient& operator=(const FLocalIpcClient&) = delete;

        [[nodiscard]] static std::expected<FLocalIpcClient, FLocalIpcError> Connect(
            std::string SocketPath,
            std::chrono::milliseconds Timeout = std::chrono::milliseconds(5000));

        /**
         * 发送一条带 id 的 NDJSON JSON-RPC 请求并等待相同 id 的响应。
         * Params 为空表示省略 params。成功时返回 result；JSON-RPC error 映射为 Protocol。
         */
        [[nodiscard]] std::expected<FJsonValue, FLocalIpcError> Call(
            std::string_view Method,
            const FJsonValue* Params = nullptr,
            std::optional<std::chrono::milliseconds> Timeout = std::nullopt);

        void Close() noexcept;

    private:
        struct FImpl;
        explicit FLocalIpcClient(std::unique_ptr<FImpl> InImpl) noexcept;
        std::unique_ptr<FImpl> Impl;
    };

    struct FLocalIpcResolveRequest
    {
        /** 显式 --connect。非空时直接采用，不再查看实例目录。 */
        std::optional<std::string> ConnectPath;
        /** 调用方已经读到的 AGENT_ENGINE_ENDPOINT。优先级低于 ConnectPath。 */
        std::optional<std::string> Endpoint;
        /** --instance。优先级低于 Endpoint。 */
        std::optional<std::string> InstanceName;
        /** 覆盖默认运行目录。不创建目录，也不删除别人的 socket。 */
        std::optional<std::filesystem::path> RuntimeDirectory;
    };

    /**
     * 按 --connect、AGENT_ENGINE_ENDPOINT、--instance、唯一活实例的顺序解析 socket 路径。
     * 0 个活实例返回 NotFound，多个返回 AmbiguousInstance。pid 已死的元数据视为不存在，不会被删除。
     */
    [[nodiscard]] std::expected<std::string, FLocalIpcError> ResolveInstanceSocket(
        const FLocalIpcResolveRequest& Request);
}
