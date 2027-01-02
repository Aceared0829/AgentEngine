#pragma once

#include <AgentEngine/CLI/Registry.h>
#include <AgentEngine/Protocol/CommandExecutor.h>
#include <AgentEngine/Protocol/JsonRpc.h>

#include <optional>
#include <string>
#include <string_view>

namespace AgentEngine
{
    inline constexpr std::string_view CommandRpcProtocolName = "agentengine.commands";
    inline constexpr std::int64_t CommandRpcSchemaVersion = 1;

    /** 稳定的命令失败。parameter 为空时编码里省略该字段。 */
    struct FCommandFailure
    {
        std::string Code;
        std::string Message;
        std::string Parameter;
        int ExitCode = 1;
    };

    /**
     * 把命令失败编成 JSON-RPC InvalidParams。
     * message 与 data 都是同一份对象，便于只保留 message 的传输层还原退出码。
     */
    [[nodiscard]] FJsonRpcError MakeCommandFailure(const FCommandFailure& Failure);

    /** 接受失败对象的 JSON，或 `JSON-RPC error <code>: <json>`。无法识别时返回空。 */
    [[nodiscard]] std::optional<FCommandFailure> ParseCommandFailure(std::string_view RpcMessage);

    /** 按本地 Run 的规则把 CommandError 映射为退出码和稳定错误码。 */
    [[nodiscard]] FCommandFailure FailureFromCommandError(const CommandError& Error);

    /**
     * 注册 agent.handshake、agent.ping、commands.list、commands.help、
     * commands.invoke、commands.schema 和 commands.run。
     * Registry 必须覆盖路由器的整个使用期。Executor 为空时在调用线程直接执行，此处不加锁。
     * 此重载没有命令上下文，对象解析会失败；结构化 schema 也不会拿到类型表。
     */
    void RegisterCommandRpc(FJsonRpcRouter& Router, const CommandRegistry& Registry,
                            const FCommandExecutor* Executor = nullptr);

    /**
     * Context 与 Types 必须覆盖路由器的整个使用期。
     * InvokeJson 仍使用 Registry 内部的类型表；Types 只交给 BuildInputSchema / BuildResultSchema。
     */
    void RegisterCommandRpc(FJsonRpcRouter& Router, const CommandRegistry& Registry,
                            const CommandContext& Context, const TypeRegistry* Types,
                            const FCommandExecutor* Executor = nullptr);
}
