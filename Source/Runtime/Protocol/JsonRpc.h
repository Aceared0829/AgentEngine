#pragma once

#include <AgentEngine/Core/Serialization/Json.h>

#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace AgentEngine
{
    /** JSON-RPC 2.0 标准错误码。数值只追加，不复用。 */
    enum class EJsonRpcError : int
    {
        ParseError = -32700,
        InvalidRequest = -32600,
        MethodNotFound = -32601,
        InvalidParams = -32602,
        InternalError = -32603,
    };

    struct FJsonRpcError
    {
        int Code = static_cast<int>(EJsonRpcError::InternalError);
        std::string Message;
        std::optional<FJsonValue> Data;
    };

    /**
     * Params 在调用期间有效；省略 params 时为 nullptr。
     * 指针只指向数组或对象，调用方不得保存到调用结束之后。
     */
    using FJsonRpcHandler = std::function<std::expected<FJsonValue, FJsonRpcError>(const FJsonValue* Params)>;

    /**
     * 单条 JSON-RPC 2.0 路由器。不实现批量数组：顶层数组一律回 Invalid Request。
     * 对象键由 FJsonValue 的有序 map 序列化，响应字节逐次稳定。
     */
    class FJsonRpcRouter
    {
    public:
        void Add(std::string Method, FJsonRpcHandler Handler);

        /**
         * 通知（没有 id 成员）成功时返回 nullopt，也不为方法缺失或处理器失败回包。
         * 请求返回恰好一条 JSON 响应。解析失败时 id 为 null。
         * 处理器抛出的异常变成 Internal error，不会继续向外传播。
         */
        [[nodiscard]] std::optional<std::string> Dispatch(std::string_view Message) const;

    private:
        std::map<std::string, FJsonRpcHandler, std::less<>> Handlers;
    };
}
