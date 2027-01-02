#include <AgentEngine/Protocol/JsonRpc.h>

#include <exception>
#include <utility>

namespace AgentEngine
{
    namespace
    {
        [[nodiscard]] bool IsValidId(const FJsonValue& Value) noexcept
        {
            return Value.IsNull() || Value.IsString() || Value.IsNumber();
        }

        // GCC 16 在 -O3 下会把对象型 FJsonValue 直接 emplace 进 std::map 的析构路径误报为未初始化。
        // 装箱保持不可内联，避免这条标准库误报进入仓库目标的警告门槛。
#if defined(__GNUC__) && !defined(__clang__)
        [[gnu::noinline, gnu::noipa]]
#endif
        FJsonValue BoxObject(FJsonValue::Object Value)
        {
            return FJsonValue(std::move(Value));
        }

        [[nodiscard]] std::string ErrorResponse(const FJsonValue* Id, const FJsonRpcError& Error)
        {
            FJsonValue::Object ErrorObject;
            ErrorObject.emplace("code", FJsonValue(static_cast<std::int64_t>(Error.Code)));
            if (Error.Data.has_value())
                ErrorObject.emplace("data", *Error.Data);
            ErrorObject.emplace("message", FJsonValue(Error.Message));

            FJsonValue::Object Response;
            Response.emplace("error", BoxObject(std::move(ErrorObject)));
            Response.emplace("id", Id != nullptr ? *Id : FJsonValue(nullptr));
            Response.emplace("jsonrpc", FJsonValue("2.0"));
            return BoxObject(std::move(Response)).Serialize();
        }

        [[nodiscard]] std::string ResultResponse(const FJsonValue& Id, FJsonValue Result)
        {
            FJsonValue::Object Response;
            Response.emplace("id", Id);
            Response.emplace("jsonrpc", FJsonValue("2.0"));
            Response.emplace("result", std::move(Result));
            return BoxObject(std::move(Response)).Serialize();
        }

        [[nodiscard]] std::string FallbackInternal(const FJsonValue* Id)
        {
            try
            {
                return ErrorResponse(Id, FJsonRpcError{
                    static_cast<int>(EJsonRpcError::InternalError),
                    "Internal error",
                    std::nullopt});
            }
            catch (...)
            {
                return R"({"error":{"code":-32603,"message":"Internal error"},"id":null,"jsonrpc":"2.0"})";
            }
        }
    }

    void FJsonRpcRouter::Add(std::string Method, FJsonRpcHandler Handler)
    {
        Handlers.insert_or_assign(std::move(Method), std::move(Handler));
    }

    std::optional<std::string> FJsonRpcRouter::Dispatch(std::string_view Message) const
    {
        const FJsonValue* IdPointer = nullptr;
        bool bHasId = false;
        // 只有已经确认是合法通知（没有 id）后，失败才静默。解析阶段的异常仍要回错误。
        bool bSilentNotification = false;
        FJsonValue IdCopy;
        try
        {
            auto Parsed = FJsonValue::Parse(Message);
            if (!Parsed)
            {
                return ErrorResponse(nullptr, FJsonRpcError{
                    static_cast<int>(EJsonRpcError::ParseError),
                    "Parse error",
                    std::nullopt});
            }
            if (Parsed->IsArray() || !Parsed->IsObject())
            {
                return ErrorResponse(nullptr, FJsonRpcError{
                    static_cast<int>(EJsonRpcError::InvalidRequest),
                    "Invalid Request",
                    std::nullopt});
            }

            const FJsonValue::Object& Object = Parsed->AsObject();
            if (const auto IdIt = Object.find("id"); IdIt != Object.end())
            {
                if (!IsValidId(IdIt->second))
                {
                    return ErrorResponse(nullptr, FJsonRpcError{
                        static_cast<int>(EJsonRpcError::InvalidRequest),
                        "Invalid Request",
                        std::nullopt});
                }
                IdCopy = IdIt->second;
                IdPointer = &IdCopy;
                bHasId = true;
            }

            const auto VersionIt = Object.find("jsonrpc");
            const auto MethodIt = Object.find("method");
            const bool bVersionOk = VersionIt != Object.end() && VersionIt->second.IsString() &&
                VersionIt->second.AsString() == "2.0";
            const bool bMethodOk = MethodIt != Object.end() && MethodIt->second.IsString();
            if (!bVersionOk || !bMethodOk)
            {
                return ErrorResponse(IdPointer, FJsonRpcError{
                    static_cast<int>(EJsonRpcError::InvalidRequest),
                    "Invalid Request",
                    std::nullopt});
            }

            const FJsonValue* Params = nullptr;
            if (const auto ParamsIt = Object.find("params"); ParamsIt != Object.end())
            {
                if (!ParamsIt->second.IsArray() && !ParamsIt->second.IsObject())
                {
                    return ErrorResponse(IdPointer, FJsonRpcError{
                        static_cast<int>(EJsonRpcError::InvalidRequest),
                        "Invalid Request",
                        std::nullopt});
                }
                Params = &ParamsIt->second;
            }

            if (!bHasId)
                bSilentNotification = true;

            const auto HandlerIt = Handlers.find(MethodIt->second.AsString());
            if (HandlerIt == Handlers.end())
            {
                if (bSilentNotification)
                    return std::nullopt;
                return ErrorResponse(IdPointer, FJsonRpcError{
                    static_cast<int>(EJsonRpcError::MethodNotFound),
                    "Method not found",
                    std::nullopt});
            }

            std::expected<FJsonValue, FJsonRpcError> Result = HandlerIt->second(Params);
            if (bSilentNotification)
                return std::nullopt;
            if (!Result)
                return ErrorResponse(IdPointer, Result.error());
            return ResultResponse(*IdPointer, std::move(*Result));
        }
        catch (...)
        {
            if (bSilentNotification)
                return std::nullopt;
            return FallbackInternal(bHasId ? IdPointer : nullptr);
        }
    }
}
