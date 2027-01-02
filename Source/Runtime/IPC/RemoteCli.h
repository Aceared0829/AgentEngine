#pragma once

#include <AgentEngine/IPC/LocalIpc.h>
#include <AgentEngine/Protocol/McpServer.h>

#include <chrono>
#include <optional>
#include <ostream>
#include <span>
#include <string_view>
#include <vector>

namespace AgentEngine
{
    /**
     * 把参数原样交给宿主的 commands.run。
     * 文本、--json 和退出码 0/2/3/4/5 与 CommandRegistry::Run 一致。
     * 传输失败返回 1，错误码为 HOST_UNAVAILABLE、HOST_TIMEOUT 或 AMBIGUOUS_INSTANCE。
     * FLocalIpcClient::Call 会改写连接缓冲；对象本身必须是可修改的。
     */
    int RunRemoteCli(FLocalIpcClient& Client, std::span<const std::string_view> Arguments, std::ostream& Out,
                     std::ostream& Err);

    [[nodiscard]] std::expected<FLocalIpcClient, FLocalIpcError> ConnectRemoteCli(
        const FLocalIpcResolveRequest& Request,
        std::chrono::milliseconds Timeout = std::chrono::milliseconds(5000));

    /** 先按 ResolveInstanceSocket 连接，再执行 RunRemoteCli。连接失败不会占用 2/3/4/5。 */
    int RunResolvedRemoteCli(const FLocalIpcResolveRequest& Request, std::span<const std::string_view> Arguments,
                             std::ostream& Out, std::ostream& Err,
                             std::chrono::milliseconds Timeout = std::chrono::milliseconds(5000));

    /** 与 CommandRegistry::Run 相同的 --json 位置规则。 */
    [[nodiscard]] bool RemoteCliUsesJson(std::span<const std::string_view> Arguments) noexcept;

    /** 连接失败写到 Out（--json）或 Err，并返回 1。 */
    int ReportHostFailure(const FLocalIpcError& Error, bool bJson, std::ostream& Out, std::ostream& Err);

    /**
     * 通过 commands.list / commands.schema / commands.invoke 实现 ICommandBackend。
     * Client 必须覆盖本对象的使用期。目录在首次列举后缓存，不是线程安全的。
     */
    class FRemoteCommandBackend final : public ICommandBackend
    {
    public:
        explicit FRemoteCommandBackend(FLocalIpcClient& Client);

        [[nodiscard]] std::expected<std::vector<FTool>, FJsonRpcError> ListTools() override;
        [[nodiscard]] std::expected<FResult, FJsonRpcError> CallTool(std::string_view Name,
                                                                     const FJsonValue::Object& Arguments) override;

    private:
        [[nodiscard]] std::expected<const std::vector<FTool>*, FJsonRpcError> EnsureTools();

        FLocalIpcClient* Client = nullptr;
        std::optional<std::vector<FTool>> Cached;
    };
}
