#include <AgentEngine/Protocol/McpServer.h>

#include <AgentEngine/Protocol/CommandRpc.h>
#include <AgentEngine/Protocol/Framing.h>
#include <AgentEngine/Version.h>

#include <array>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <iostream>
#include <memory>
#include <string_view>
#include <utility>

namespace AgentEngine
{
    namespace
    {
        constexpr std::array<std::string_view, 3> SupportedProtocolVersions{
            "2024-11-05",
            "2025-03-26",
            "2025-06-18",
        };

        [[nodiscard]] FJsonRpcError InvalidParams(std::string Message)
        {
            return FJsonRpcError{
                static_cast<int>(EJsonRpcError::InvalidParams),
                std::move(Message),
                std::nullopt};
        }

        [[nodiscard]] bool IsMcpToolName(std::string_view Name)
        {
            if (Name.empty())
                return false;
            for (const unsigned char Byte : Name)
            {
                const bool bDigit = Byte >= '0' && Byte <= '9';
                const bool bUpper = Byte >= 'A' && Byte <= 'Z';
                const bool bLower = Byte >= 'a' && Byte <= 'z';
                if (!bDigit && !bUpper && !bLower && Byte != '_' && Byte != '-')
                    return false;
            }
            return true;
        }

        [[nodiscard]] std::string MakeToolName(std::string_view Category, std::string_view Name)
        {
            std::string Result;
            Result.reserve(Category.size() + 1 + Name.size());
            Result.append(Category);
            Result.push_back('_');
            Result.append(Name);
            return Result;
        }

        [[nodiscard]] std::string SummaryOf(std::string_view Description)
        {
            return std::string(Description.substr(0, Description.find('\n')));
        }

        [[nodiscard]] bool IsSupportedProtocol(std::string_view Version)
        {
            for (const std::string_view Supported : SupportedProtocolVersions)
            {
                if (Supported == Version)
                    return true;
            }
            return false;
        }

        [[nodiscard]] FJsonValue ErrorObject(const FCommandFailure& Failure)
        {
            FJsonValue::Object Error;
            Error.emplace("code", Failure.Code);
            Error.emplace("message", Failure.Message);
            if (!Failure.Parameter.empty())
                Error.emplace("parameter", Failure.Parameter);
            return FJsonValue(std::move(Error));
        }

        [[nodiscard]] FJsonValue MakeToolResult(const FJsonValue& Structured, const FCommandFailure* Failure)
        {
            const bool bIsError = Failure != nullptr;
            const FJsonValue Payload = bIsError ? ErrorObject(*Failure) : Structured;
            FJsonValue::Object Item;
            Item.emplace("text", Payload.Serialize());
            Item.emplace("type", std::string("text"));
            FJsonValue::Array Content;
            Content.emplace_back(FJsonValue(std::move(Item)));
            FJsonValue::Object Result;
            Result.emplace("content", FJsonValue(std::move(Content)));
            if (bIsError)
                Result.emplace("error", Payload);
            Result.emplace("isError", bIsError);
            if (Payload.IsObject())
                Result.emplace("structuredContent", Payload);
            return FJsonValue(std::move(Result));
        }

        [[nodiscard]] FJsonValue MakeToolResult(const ICommandBackend::FResult& Result)
        {
            if (!Result.bIsError)
                return MakeToolResult(Result.Structured, nullptr);
            const FCommandFailure Failure{Result.Code, Result.Message, Result.Parameter, 5};
            return MakeToolResult(Result.Structured, &Failure);
        }

        [[nodiscard]] std::expected<FJsonValue, FJsonRpcError> Initialize(const FJsonValue* Params)
        {
            if (Params == nullptr || !Params->IsObject())
                return std::unexpected(InvalidParams("Invalid params"));
            const auto VersionIt = Params->AsObject().find("protocolVersion");
            if (VersionIt == Params->AsObject().end() || !VersionIt->second.IsString())
                return std::unexpected(InvalidParams("Invalid params"));
            const std::string& Version = VersionIt->second.AsString();
            const std::string Negotiated = IsSupportedProtocol(Version)
                ? Version
                : std::string(SupportedProtocolVersions.back());
            FJsonValue::Object Capabilities;
            Capabilities.emplace("tools", FJsonValue(FJsonValue::Object{}));
            FJsonValue::Object ServerInfo;
            ServerInfo.emplace("name", std::string("AgentEngine"));
            ServerInfo.emplace("version", std::string(GetVersion()));
            FJsonValue::Object Result;
            Result.emplace("capabilities", FJsonValue(std::move(Capabilities)));
            Result.emplace("protocolVersion", Negotiated);
            Result.emplace("serverInfo", FJsonValue(std::move(ServerInfo)));
            return FJsonValue(std::move(Result));
        }

        void AddCommonMethods(FJsonRpcRouter& Router)
        {
            Router.Add("initialize", [](const FJsonValue* Params) { return Initialize(Params); });
            Router.Add("notifications/initialized", [](const FJsonValue*) -> std::expected<FJsonValue, FJsonRpcError> {
                return FJsonValue(FJsonValue::Object{});
            });
            Router.Add("ping", [](const FJsonValue*) -> std::expected<FJsonValue, FJsonRpcError> {
                return FJsonValue(FJsonValue::Object{});
            });
        }

        [[nodiscard]] FJsonValue ToolArray(const std::vector<ICommandBackend::FTool>& Tools)
        {
            FJsonValue::Array Items;
            Items.reserve(Tools.size());
            for (const ICommandBackend::FTool& Tool : Tools)
            {
                FJsonValue::Object Item;
                Item.emplace("description", Tool.Description);
                Item.emplace("inputSchema", Tool.InputSchema);
                Item.emplace("name", Tool.Name);
                Items.emplace_back(FJsonValue(std::move(Item)));
            }
            FJsonValue::Object Result;
            Result.emplace("tools", FJsonValue(std::move(Items)));
            return FJsonValue(std::move(Result));
        }

        [[nodiscard]] std::expected<const FJsonValue::Object*, FJsonRpcError> ArgumentsOf(const FJsonValue* Params,
                                                                                          std::string& Name)
        {
            if (Params == nullptr || !Params->IsObject())
                return std::unexpected(InvalidParams("Invalid params"));
            const FJsonValue::Object& Object = Params->AsObject();
            const auto NameIt = Object.find("name");
            if (NameIt == Object.end() || !NameIt->second.IsString())
                return std::unexpected(InvalidParams("Invalid params"));
            Name = NameIt->second.AsString();
            if (const auto Arguments = Object.find("arguments"); Arguments != Object.end())
            {
                if (!Arguments->second.IsObject())
                    return std::unexpected(InvalidParams("Invalid params"));
                return &Arguments->second.AsObject();
            }
            static const FJsonValue::Object Empty;
            return &Empty;
        }

        struct FLocalTools
        {
            const CommandRegistry* Registry = nullptr;
            const CommandContext* Context = nullptr;
            std::vector<ICommandBackend::FTool> Tools;
        };

        [[nodiscard]] const CommandContext& ContextOrEmpty(const CommandContext* Context)
        {
            static const CommandContext Empty;
            return Context != nullptr ? *Context : Empty;
        }

        [[nodiscard]] const ICommandBackend::FTool* FindTool(const std::vector<ICommandBackend::FTool>& Tools,
                                                             std::string_view Name)
        {
            for (const ICommandBackend::FTool& Tool : Tools)
            {
                if (Tool.Name == Name)
                    return &Tool;
            }
            return nullptr;
        }

        [[nodiscard]] bool StartsWithContentLength(std::string_view Line)
        {
            constexpr std::string_view Prefix = "Content-Length:";
            if (Line.size() < Prefix.size())
                return false;
            for (std::size_t Index = 0; Index < Prefix.size(); ++Index)
            {
                const auto A = static_cast<unsigned char>(Line[Index]);
                const auto B = static_cast<unsigned char>(Prefix[Index]);
                if (std::tolower(A) != std::tolower(B))
                    return false;
            }
            return true;
        }

        [[nodiscard]] std::optional<std::size_t> ParseContentLength(std::string_view Line)
        {
            const std::size_t Colon = Line.find(':');
            if (Colon == std::string_view::npos)
                return std::nullopt;
            std::string_view Value = Line.substr(Colon + 1);
            while (!Value.empty() && (Value.front() == ' ' || Value.front() == '\t'))
                Value.remove_prefix(1);
            while (!Value.empty() && (Value.back() == ' ' || Value.back() == '\t'))
                Value.remove_suffix(1);
            if (Value.empty())
                return std::nullopt;
            std::size_t Length = 0;
            const auto [Pointer, Code] = std::from_chars(Value.data(), Value.data() + Value.size(), Length);
            if (Code != std::errc{} || Pointer != Value.data() + Value.size())
                return std::nullopt;
            if (Length > DefaultMaxFrameBytes)
                return std::nullopt;
            return Length;
        }

        [[nodiscard]] bool WriteResponse(std::ostream& Out, const std::optional<std::string>& Response,
                                         bool bContentLength)
        {
            if (!Response)
                return true;
            if (bContentLength)
            {
                const auto Encoded = FFrameCodec(EFrameFormat::ContentLength).Encode(*Response);
                if (!Encoded)
                    return false;
                Out.write(Encoded->data(), static_cast<std::streamsize>(Encoded->size()));
            }
            else
            {
                if (Response->find('\n') != std::string::npos || Response->find('\r') != std::string::npos)
                    return false;
                Out.write(Response->data(), static_cast<std::streamsize>(Response->size()));
                Out.put('\n');
            }
            if (!Out)
                return false;
            Out.flush();
            return Out.good();
        }

        /**
         * MCP stdio 规范使用 NDJSON；同时兼容旧客户端的 Content-Length 帧。
         * 按行读取避免在交互式管道上等待固定 4096 字节。
         */
        int Pump(std::istream& In, std::ostream& Out, FJsonRpcRouter& Router)
        {
            std::string Line;
            while (std::getline(In, Line))
            {
                if (!Line.empty() && Line.back() == '\r')
                    Line.pop_back();
                if (Line.empty())
                    continue;
                if (!StartsWithContentLength(Line))
                {
                    if (Line.size() > DefaultMaxFrameBytes)
                        return 1;
                    const std::optional<std::string> Response = Router.Dispatch(Line);
                    if (!WriteResponse(Out, Response, false))
                        return 1;
                    continue;
                }

                std::optional<std::size_t> Length = ParseContentLength(Line);
                std::string HeaderLine;
                while (std::getline(In, HeaderLine))
                {
                    if (!HeaderLine.empty() && HeaderLine.back() == '\r')
                        HeaderLine.pop_back();
                    if (HeaderLine.empty())
                        break;
                    if (HeaderLine.find_first_of("\r\n") != std::string::npos)
                        return 1;
                    if (StartsWithContentLength(HeaderLine))
                    {
                        if (Length.has_value())
                            return 1;
                        Length = ParseContentLength(HeaderLine);
                        if (!Length.has_value())
                            return 1;
                    }
                }
                if (!Length.has_value() || !In)
                    return 1;
                std::string Body(*Length, '\0');
                if (*Length > 0)
                {
                    In.read(Body.data(), static_cast<std::streamsize>(*Length));
                    if (In.gcount() != static_cast<std::streamsize>(*Length))
                        return 1;
                }
                const std::optional<std::string> Response = Router.Dispatch(Body);
                if (!WriteResponse(Out, Response, true))
                    return 1;
            }
            return In.bad() ? 1 : 0;
        }
    }

    RegistrationResult RegisterMcpServer(FJsonRpcRouter& Router, const CommandRegistry& Registry,
                                         const CommandContext* Context, const TypeRegistry* Types)
    {
        auto State = std::make_shared<FLocalTools>();
        State->Registry = &Registry;
        State->Context = Context;
        std::vector<std::string> Seen;
        for (const Command* Entry : Registry.All())
        {
            ICommandBackend::FTool Tool;
            Tool.Name = MakeToolName(Entry->Category, Entry->Name);
            if (!IsMcpToolName(Tool.Name))
                return std::unexpected("Invalid MCP tool name " + Tool.Name);
            for (const std::string& Existing : Seen)
            {
                if (Existing == Tool.Name)
                    return std::unexpected("Duplicate MCP tool " + Tool.Name);
            }
            if (Entry->BuildInputSchema == nullptr)
                return std::unexpected("Command " + Entry->Category + " " + Entry->Name + " is missing BuildInputSchema");
            auto Schema = Entry->BuildInputSchema(Types);
            if (!Schema)
                return std::unexpected(Schema.error().Message);
            Tool.Description = SummaryOf(Entry->Description);
            Tool.InputSchema = std::move(*Schema);
            Tool.Category = Entry->Category;
            Tool.CommandName = Entry->Name;
            Seen.push_back(Tool.Name);
            State->Tools.push_back(std::move(Tool));
        }

        AddCommonMethods(Router);
        Router.Add("tools/list", [State](const FJsonValue* Params) -> std::expected<FJsonValue, FJsonRpcError> {
            if (Params != nullptr && !Params->IsObject())
                return std::unexpected(InvalidParams("Invalid params"));
            return ToolArray(State->Tools);
        });
        Router.Add("tools/call", [State](const FJsonValue* Params) -> std::expected<FJsonValue, FJsonRpcError> {
            std::string Name;
            auto Arguments = ArgumentsOf(Params, Name);
            if (!Arguments)
                return std::unexpected(Arguments.error());
            const ICommandBackend::FTool* Tool = FindTool(State->Tools, Name);
            if (Tool == nullptr)
                return std::unexpected(InvalidParams("Unknown tool"));
            auto Invoked = State->Registry->InvokeJson(Tool->Category, Tool->CommandName, ContextOrEmpty(State->Context),
                                                       **Arguments);
            if (!Invoked)
            {
                const FCommandFailure Failure = FailureFromCommandError(Invoked.error());
                return MakeToolResult(FJsonValue(nullptr), &Failure);
            }
            return MakeToolResult(*Invoked, nullptr);
        });
        return {};
    }

    RegistrationResult RegisterMcpServer(FJsonRpcRouter& Router, ICommandBackend& Backend)
    {
        AddCommonMethods(Router);
        Router.Add("tools/list", [&Backend](const FJsonValue* Params) -> std::expected<FJsonValue, FJsonRpcError> {
            if (Params != nullptr && !Params->IsObject())
                return std::unexpected(InvalidParams("Invalid params"));
            auto Tools = Backend.ListTools();
            if (!Tools)
                return std::unexpected(Tools.error());
            for (std::size_t Index = 0; Index < Tools->size(); ++Index)
            {
                const std::string& Name = (*Tools)[Index].Name;
                if (!IsMcpToolName(Name))
                    return std::unexpected(FJsonRpcError{static_cast<int>(EJsonRpcError::InternalError),
                                                         "Invalid MCP tool name " + Name, std::nullopt});
                for (std::size_t Other = 0; Other < Index; ++Other)
                {
                    if ((*Tools)[Other].Name == Name)
                        return std::unexpected(FJsonRpcError{static_cast<int>(EJsonRpcError::InternalError),
                                                             "Duplicate MCP tool " + Name, std::nullopt});
                }
            }
            return ToolArray(*Tools);
        });
        Router.Add("tools/call", [&Backend](const FJsonValue* Params) -> std::expected<FJsonValue, FJsonRpcError> {
            std::string Name;
            auto Arguments = ArgumentsOf(Params, Name);
            if (!Arguments)
                return std::unexpected(Arguments.error());
            auto Called = Backend.CallTool(Name, **Arguments);
            if (!Called)
                return std::unexpected(Called.error());
            return MakeToolResult(*Called);
        });
        return {};
    }

    int RunMcpStdio(std::istream& In, std::ostream& Out, const CommandRegistry& Registry, const CommandContext* Context,
                    const TypeRegistry* Types)
    {
        FJsonRpcRouter Router;
        if (auto Registered = RegisterMcpServer(Router, Registry, Context, Types); !Registered)
        {
            std::cerr << Registered.error() << '\n';
            return 1;
        }
        return Pump(In, Out, Router);
    }

    int RunMcpStdio(std::istream& In, std::ostream& Out, ICommandBackend& Backend)
    {
        FJsonRpcRouter Router;
        if (auto Registered = RegisterMcpServer(Router, Backend); !Registered)
        {
            std::cerr << Registered.error() << '\n';
            return 1;
        }
        return Pump(In, Out, Router);
    }
}
