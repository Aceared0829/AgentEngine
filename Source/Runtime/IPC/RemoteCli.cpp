#include <AgentEngine/IPC/RemoteCli.h>

#include <AgentEngine/Protocol/CommandRpc.h>

#include <iostream>
#include <iterator>
#include <sstream>
#include <utility>
#include <vector>

namespace AgentEngine
{
    namespace
    {
        struct FNormalizedArgs
        {
            std::span<const std::string_view> Values;
            bool bJson = false;
        };

        [[nodiscard]] FNormalizedArgs Normalize(std::span<const std::string_view> Arguments) noexcept
        {
            bool bJson = !Arguments.empty() && Arguments.front() == "--json";
            if (bJson)
                Arguments = Arguments.subspan(1);
            if (!Arguments.empty() && Arguments.back() == "--json" && Arguments.size() % 2 == 1)
            {
                Arguments = Arguments.first(Arguments.size() - 1);
                bJson = true;
            }
            return {Arguments, bJson};
        }

        [[nodiscard]] bool NeedsStdin(std::span<const std::string_view> Arguments) noexcept
        {
            const FNormalizedArgs Normalized = Normalize(Arguments);
            const std::span<const std::string_view> Args = Normalized.Values;
            if (Args.size() >= 2 && Args[0] == "commands")
                return false;
            if (Args.size() <= 2 || (Args.size() - 2) % 2 != 0)
                return false;
            bool bInputJson = false;
            for (std::size_t Index = 2; Index < Args.size(); Index += 2)
            {
                if (!Args[Index].starts_with("--"))
                    return false;
                if (Args[Index] == "--input-json")
                {
                    if (bInputJson || Args.size() != 4)
                        return false;
                    bInputJson = true;
                    if (Args[Index + 1] == "-")
                        return true;
                }
            }
            return false;
        }

        [[nodiscard]] std::pair<std::string, std::string> HostFailureText(const FLocalIpcError& Error)
        {
            if (Error.Code == ELocalIpcError::Timeout)
                return {"HOST_TIMEOUT", Error.Message.empty() ? std::string("Host timed out") : Error.Message};
            if (Error.Code == ELocalIpcError::AmbiguousInstance)
            {
                return {"AMBIGUOUS_INSTANCE",
                        Error.Message.empty() ? std::string("multiple live instances") : Error.Message};
            }
            return {"HOST_UNAVAILABLE", Error.Message.empty() ? std::string("Host unavailable") : Error.Message};
        }

        [[nodiscard]] FJsonRpcError TransportError(const FLocalIpcError& Error)
        {
            return FJsonRpcError{
                static_cast<int>(EJsonRpcError::InternalError),
                Error.Message.empty() ? std::string("Host unavailable") : Error.Message,
                std::nullopt};
        }

        [[nodiscard]] std::expected<FJsonValue, FJsonRpcError> CallMethod(FLocalIpcClient& Client, std::string_view Method,
                                                                          const FJsonValue* Params)
        {
            auto Result = Client.Call(Method, Params);
            if (!Result)
                return std::unexpected(TransportError(Result.error()));
            return std::move(*Result);
        }

        int ReportInputFailure(std::string_view Message, bool bJson, std::ostream& Out, std::ostream& Err)
        {
            if (bJson)
            {
                FJsonValue::Object Body;
                Body.emplace("code", FJsonValue("INPUT_TOO_LARGE"));
                Body.emplace("message", FJsonValue(std::string(Message)));
                FJsonValue::Object Envelope;
                Envelope.emplace("error", FJsonValue(std::move(Body)));
                Envelope.emplace("ok", FJsonValue(false));
                Envelope.emplace("schemaVersion", FJsonValue(std::int64_t{1}));
                Out << FJsonValue(std::move(Envelope)).Serialize() << '\n';
                Out.flush();
            }
            else
            {
                Err << "INPUT_TOO_LARGE " << Message << '\n';
                Err.flush();
            }
            return 4;
        }
    }

    bool RemoteCliUsesJson(std::span<const std::string_view> Arguments) noexcept
    {
        return Normalize(Arguments).bJson;
    }

    int ReportHostFailure(const FLocalIpcError& Error, bool bJson, std::ostream& Out, std::ostream& Err)
    {
        const auto [Code, Message] = HostFailureText(Error);
        if (bJson)
        {
            FJsonValue::Object Body;
            Body.emplace("code", Code);
            Body.emplace("message", Message);
            FJsonValue::Object Envelope;
            Envelope.emplace("error", FJsonValue(std::move(Body)));
            Envelope.emplace("ok", false);
            Envelope.emplace("schemaVersion", std::int64_t{1});
            Out << FJsonValue(std::move(Envelope)).Serialize() << '\n';
            Out.flush();
        }
        else
        {
            Err << Code << ' ' << Message << '\n';
            Err.flush();
        }
        return 1;
    }

    int RunRemoteCli(FLocalIpcClient& Client, std::span<const std::string_view> Arguments, std::ostream& Out,
                     std::ostream& Err)
    {
        FJsonValue::Array Items;
        Items.reserve(Arguments.size());
        for (const std::string_view Argument : Arguments)
            Items.emplace_back(std::string(Argument));
        FJsonValue::Object Params;
        Params.emplace("arguments", FJsonValue(std::move(Items)));
        if (NeedsStdin(Arguments))
        {
            constexpr std::size_t MaxStdinBytes = 16u * 1024u * 1024u;
            std::string Stdin;
            char Buffer[8192];
            while (std::cin)
            {
                std::cin.read(Buffer, sizeof(Buffer));
                const std::streamsize Count = std::cin.gcount();
                if (Count <= 0)
                    break;
                if (Stdin.size() + static_cast<std::size_t>(Count) > MaxStdinBytes)
                {
                    return ReportInputFailure("stdin exceeds 16 MiB limit", RemoteCliUsesJson(Arguments), Out, Err);
                }
                Stdin.append(Buffer, static_cast<std::size_t>(Count));
            }
            Params.emplace("stdin", std::move(Stdin));
        }
        const FJsonValue ParamsValue(std::move(Params));
        auto Result = Client.Call("commands.run", &ParamsValue);
        if (!Result)
        {
            if (Result.error().Code == ELocalIpcError::FrameTooLarge)
                return ReportInputFailure("request exceeds 16 MiB frame limit", RemoteCliUsesJson(Arguments), Out, Err);
            return ReportHostFailure(Result.error(), RemoteCliUsesJson(Arguments), Out, Err);
        }
        if (!Result->IsObject())
        {
            return ReportHostFailure(FLocalIpcError{ELocalIpcError::Protocol, "commands.run result is not an object"},
                                     RemoteCliUsesJson(Arguments), Out, Err);
        }
        const FJsonValue::Object& Object = Result->AsObject();
        const auto Exit = Object.find("exitCode");
        const auto Stdout = Object.find("stdout");
        const auto Stderr = Object.find("stderr");
        if (Exit == Object.end() || !Exit->second.IsInteger() || Exit->second.IsUnsignedInteger() ||
            Stdout == Object.end() || !Stdout->second.IsString() ||
            Stderr == Object.end() || !Stderr->second.IsString())
        {
            return ReportHostFailure(FLocalIpcError{ELocalIpcError::Protocol, "commands.run result is incomplete"},
                                     RemoteCliUsesJson(Arguments), Out, Err);
        }
        Out.write(Stdout->second.AsString().data(), static_cast<std::streamsize>(Stdout->second.AsString().size()));
        Err.write(Stderr->second.AsString().data(), static_cast<std::streamsize>(Stderr->second.AsString().size()));
        Out.flush();
        Err.flush();
        const std::int64_t Code = Exit->second.AsInteger();
        if (Code < 0 || Code > 255)
            return ReportHostFailure(FLocalIpcError{ELocalIpcError::Protocol, "commands.run exitCode is out of range"},
                                     RemoteCliUsesJson(Arguments), Out, Err);
        return static_cast<int>(Code);
    }

    std::expected<FLocalIpcClient, FLocalIpcError> ConnectRemoteCli(const FLocalIpcResolveRequest& Request,
                                                                    std::chrono::milliseconds Timeout)
    {
        auto Socket = ResolveInstanceSocket(Request);
        if (!Socket)
            return std::unexpected(Socket.error());
        return FLocalIpcClient::Connect(std::move(*Socket), Timeout);
    }

    int RunResolvedRemoteCli(const FLocalIpcResolveRequest& Request, std::span<const std::string_view> Arguments,
                             std::ostream& Out, std::ostream& Err, std::chrono::milliseconds Timeout)
    {
        auto Client = ConnectRemoteCli(Request, Timeout);
        if (!Client)
            return ReportHostFailure(Client.error(), RemoteCliUsesJson(Arguments), Out, Err);
        return RunRemoteCli(*Client, Arguments, Out, Err);
    }

    FRemoteCommandBackend::FRemoteCommandBackend(FLocalIpcClient& InClient)
        : Client(&InClient)
    {
    }

    std::expected<const std::vector<ICommandBackend::FTool>*, FJsonRpcError> FRemoteCommandBackend::EnsureTools()
    {
        if (Cached)
            return &(*Cached);
        auto Listed = CallMethod(*Client, "commands.list", nullptr);
        if (!Listed)
            return std::unexpected(Listed.error());
        if (!Listed->IsArray())
            return std::unexpected(TransportError(FLocalIpcError{ELocalIpcError::Protocol, "commands.list is not an array"}));
        std::vector<FTool> Tools;
        for (const FJsonValue& Item : Listed->AsArray())
        {
            if (!Item.IsObject())
                return std::unexpected(TransportError(FLocalIpcError{ELocalIpcError::Protocol, "command summary is not an object"}));
            const FJsonValue::Object& Summary = Item.AsObject();
            const auto Category = Summary.find("category");
            const auto Name = Summary.find("name");
            const auto Text = Summary.find("summary");
            if (Category == Summary.end() || !Category->second.IsString() || Name == Summary.end() ||
                !Name->second.IsString() || Text == Summary.end() || !Text->second.IsString())
            {
                return std::unexpected(TransportError(FLocalIpcError{ELocalIpcError::Protocol, "command summary is incomplete"}));
            }
            FJsonValue::Object SchemaParams;
            SchemaParams.emplace("category", Category->second.AsString());
            SchemaParams.emplace("name", Name->second.AsString());
            const FJsonValue SchemaParamsValue(std::move(SchemaParams));
            auto Schema = CallMethod(*Client, "commands.schema", &SchemaParamsValue);
            if (!Schema)
                return std::unexpected(Schema.error());
            if (!Schema->IsObject())
                return std::unexpected(TransportError(FLocalIpcError{ELocalIpcError::Protocol, "commands.schema is not an object"}));
            const auto Input = Schema->AsObject().find("inputSchema");
            if (Input == Schema->AsObject().end())
                return std::unexpected(TransportError(FLocalIpcError{ELocalIpcError::Protocol, "commands.schema is missing inputSchema"}));
            FTool Tool;
            Tool.Category = Category->second.AsString();
            Tool.CommandName = Name->second.AsString();
            Tool.Name = Tool.Category + "_" + Tool.CommandName;
            Tool.Description = Text->second.AsString();
            Tool.InputSchema = Input->second;
            for (const unsigned char Byte : Tool.Name)
            {
                const bool bOk = (Byte >= '0' && Byte <= '9') || (Byte >= 'A' && Byte <= 'Z') ||
                                 (Byte >= 'a' && Byte <= 'z') || Byte == '_' || Byte == '-';
                if (!bOk)
                {
                    return std::unexpected(FJsonRpcError{
                        static_cast<int>(EJsonRpcError::InternalError),
                        "Invalid MCP tool name " + Tool.Name,
                        std::nullopt});
                }
            }
            for (const FTool& Existing : Tools)
            {
                if (Existing.Name == Tool.Name)
                {
                    return std::unexpected(FJsonRpcError{
                        static_cast<int>(EJsonRpcError::InternalError),
                        "Duplicate MCP tool " + Tool.Name,
                        std::nullopt});
                }
            }
            Tools.push_back(std::move(Tool));
        }
        Cached = std::move(Tools);
        return &(*Cached);
    }

    std::expected<std::vector<ICommandBackend::FTool>, FJsonRpcError> FRemoteCommandBackend::ListTools()
    {
        auto Tools = EnsureTools();
        if (!Tools)
            return std::unexpected(Tools.error());
        return **Tools;
    }

    std::expected<ICommandBackend::FResult, FJsonRpcError> FRemoteCommandBackend::CallTool(
        std::string_view Name, const FJsonValue::Object& Arguments)
    {
        auto Tools = EnsureTools();
        if (!Tools)
            return std::unexpected(Tools.error());
        const FTool* Selected = nullptr;
        for (const FTool& Tool : **Tools)
        {
            if (Tool.Name == Name)
                Selected = &Tool;
        }
        if (Selected == nullptr)
            return std::unexpected(FJsonRpcError{
                static_cast<int>(EJsonRpcError::InvalidParams),
                "Unknown tool",
                std::nullopt});
        FJsonValue::Object Params;
        Params.emplace("args", FJsonValue(Arguments));
        Params.emplace("category", Selected->Category);
        Params.emplace("name", Selected->CommandName);
        const FJsonValue ParamsValue(std::move(Params));
        auto Invoked = Client->Call("commands.invoke", &ParamsValue);
        if (!Invoked)
        {
            Cached.reset();
            if (Invoked.error().Code == ELocalIpcError::Protocol)
            {
                if (const std::optional<FCommandFailure> Failure = ParseCommandFailure(Invoked.error().Message))
                {
                    FResult Result;
                    Result.bIsError = true;
                    Result.Code = Failure->Code;
                    Result.Message = Failure->Message;
                    Result.Parameter = Failure->Parameter;
                    return Result;
                }
            }
            return std::unexpected(TransportError(Invoked.error()));
        }
        FResult Result;
        Result.Structured = std::move(*Invoked);
        return Result;
    }
}
