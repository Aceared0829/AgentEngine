#pragma once

#include <AgentEngine/CLI/Registry.h>
#include <AgentEngine/Protocol/JsonRpc.h>

#include <expected>
#include <istream>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace AgentEngine
{
    /** 把命令目录转发到另一个宿主。tools/list 与 tools/call 只依赖这个接口。 */
    class ICommandBackend
    {
    public:
        struct FTool
        {
            std::string Name;
            std::string Description;
            FJsonValue InputSchema;
            std::string Category;
            std::string CommandName;
        };

        struct FResult
        {
            bool bIsError = false;
            FJsonValue Structured;
            std::string Code;
            std::string Message;
            std::string Parameter;
        };

        virtual ~ICommandBackend() = default;

        [[nodiscard]] virtual std::expected<std::vector<FTool>, FJsonRpcError> ListTools() = 0;
        [[nodiscard]] virtual std::expected<FResult, FJsonRpcError> CallTool(
            std::string_view Name, const FJsonValue::Object& Arguments) = 0;
    };

    /**
     * 注册 initialize、notifications/initialized、ping、tools/list、tools/call。
     * 工具名是 `<category>_<name>`，必须匹配 [A-Za-z0-9_-]+；重名或非法名字在注册时失败。
     * Registry、Context 必须覆盖路由器的整个使用期。Types 传给 BuildInputSchema。
     */
    [[nodiscard]] RegistrationResult RegisterMcpServer(FJsonRpcRouter& Router, const CommandRegistry& Registry,
                                                       const CommandContext* Context = nullptr,
                                                       const TypeRegistry* Types = nullptr);

    /** Backend 必须覆盖路由器的整个使用期。重名在 ListTools 时失败。 */
    [[nodiscard]] RegistrationResult RegisterMcpServer(FJsonRpcRouter& Router, ICommandBackend& Backend);

    /**
     * 用 Content-Length 帧读写 MCP。读到 EOF 返回 0。
     * 帧损坏或工具表无法注册时返回 1。
     */
    int RunMcpStdio(std::istream& In, std::ostream& Out, const CommandRegistry& Registry,
                    const CommandContext* Context = nullptr, const TypeRegistry* Types = nullptr);

    int RunMcpStdio(std::istream& In, std::ostream& Out, ICommandBackend& Backend);
}
