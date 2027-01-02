#include <AgentEngine/Protocol/CommandRpc.h>
#include <AgentEngine/Protocol/Framing.h>
#include <AgentEngine/Protocol/McpServer.h>

#include <cstdio>
#include <functional>
#include <poll.h>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <unistd.h>

namespace
{
    int Failures = 0;

    void Expect(bool Condition, const char* Message)
    {
        if (Condition)
            return;
        ++Failures;
        std::fprintf(stderr, "FAIL: %s\n", Message);
    }

    AgentEngine::Command MakeEcho()
    {
        using namespace AgentEngine;
        Command Entry;
        Entry.Category = "demo";
        Entry.Name = "echo";
        Entry.Description = "Echo text.";
        Entry.ReturnsVoid = false;
        Entry.ResultType = ValueType::String;
        Parameter Text;
        Text.Flag = "--text";
        Text.Name = "Text";
        Text.Type = ValueType::String;
        Text.Required = true;
        Entry.Parameters.push_back(std::move(Text));
        Entry.Invoke = [](const CommandContext&, std::span<const std::string> Args) -> InvocationResult {
            return Args[0];
        };
        Entry.InvokeJson = [](const CommandContext&, const TypeRegistry*,
                              const FJsonValue::Object& Input) -> std::expected<FJsonValue, CommandError> {
            const auto It = Input.find("Text");
            if (It == Input.end() || !It->second.IsString())
                return std::unexpected(CommandError{"--text", "Missing required option", CommandErrorKind::InvalidValue});
            return FJsonValue(It->second.AsString());
        };
        Entry.BuildInputSchema = [](const TypeRegistry*) -> std::expected<FJsonValue, CommandError> {
            FJsonValue::Object Field;
            Field.emplace("type", std::string("string"));
            FJsonValue::Object Properties;
            Properties.emplace("Text", FJsonValue(std::move(Field)));
            FJsonValue::Array Required;
            Required.emplace_back(std::string("Text"));
            FJsonValue::Object Root;
            Root.emplace("additionalProperties", false);
            Root.emplace("properties", FJsonValue(std::move(Properties)));
            Root.emplace("required", FJsonValue(std::move(Required)));
            Root.emplace("type", std::string("object"));
            return FJsonValue(std::move(Root));
        };
        Entry.BuildResultSchema = [](const TypeRegistry*) -> std::expected<FJsonValue, CommandError> {
            FJsonValue::Object Schema;
            Schema.emplace("type", std::string("string"));
            return FJsonValue(std::move(Schema));
        };
        return Entry;
    }

    AgentEngine::InvocationResult FailNope(const AgentEngine::CommandContext&, std::span<const std::string>)
    {
        return std::unexpected(AgentEngine::CommandError{{}, "nope"});
    }

    std::expected<AgentEngine::FJsonValue, AgentEngine::CommandError> FailNopeJson(
        const AgentEngine::CommandContext&, const AgentEngine::TypeRegistry*, const AgentEngine::FJsonValue::Object&)
    {
        return std::unexpected(AgentEngine::CommandError{{}, "nope"});
    }

    AgentEngine::InvocationResult FailReject(const AgentEngine::CommandContext&, std::span<const std::string>)
    {
        return std::unexpected(AgentEngine::CommandError{"--text", "bad value", AgentEngine::CommandErrorKind::InvalidValue});
    }

    std::expected<AgentEngine::FJsonValue, AgentEngine::CommandError> FailRejectJson(
        const AgentEngine::CommandContext&, const AgentEngine::TypeRegistry*, const AgentEngine::FJsonValue::Object&)
    {
        return std::unexpected(AgentEngine::CommandError{"--text", "bad value", AgentEngine::CommandErrorKind::InvalidValue});
    }

    AgentEngine::Command MakeFail(std::string Name, AgentEngine::InvocationResult (*Invoke)(const AgentEngine::CommandContext&, std::span<const std::string>),
                                  std::expected<AgentEngine::FJsonValue, AgentEngine::CommandError> (*InvokeJson)(
                                      const AgentEngine::CommandContext&, const AgentEngine::TypeRegistry*,
                                      const AgentEngine::FJsonValue::Object&))
    {
        using namespace AgentEngine;
        Command Entry = MakeEcho();
        Entry.Name = std::move(Name);
        Entry.Description = "Fail on purpose.";
        Entry.Invoke = Invoke;
        Entry.InvokeJson = InvokeJson;
        return Entry;
    }

    std::string Frame(std::string_view Payload)
    {
        auto Encoded = AgentEngine::FFrameCodec(AgentEngine::EFrameFormat::ContentLength).Encode(Payload);
        Expect(Encoded.has_value(), "frame encodes");
        return Encoded ? *Encoded : std::string{};
    }

    std::string Request(int Id, std::string_view Method, std::string_view ParamsJson)
    {
        std::string Body = std::string("{\"id\":") + std::to_string(Id) + ",\"jsonrpc\":\"2.0\",\"method\":\"" +
                           std::string(Method) + "\"";
        if (!ParamsJson.empty())
        {
            Body += ",\"params\":";
            Body += ParamsJson;
        }
        Body += "}";
        return Body;
    }

    const AgentEngine::FJsonValue* Field(const AgentEngine::FJsonValue::Object& Object, std::string_view Key)
    {
        const auto It = Object.find(Key);
        return It == Object.end() ? nullptr : &It->second;
    }

    class FPipeInputBuf final : public std::streambuf
    {
    public:
        explicit FPipeInputBuf(int Fd) : Fd(Fd) {}

    protected:
        int_type underflow() override
        {
            if (gptr() < egptr())
                return traits_type::to_int_type(*gptr());
            const ssize_t Count = ::read(Fd, Buffer, sizeof(Buffer));
            if (Count <= 0)
                return traits_type::eof();
            setg(Buffer, Buffer, Buffer + Count);
            return traits_type::to_int_type(*gptr());
        }

    private:
        int Fd;
        char Buffer[4096];
    };

    class FPipeOutputBuf final : public std::streambuf
    {
    public:
        explicit FPipeOutputBuf(int Fd) : Fd(Fd) {}

    protected:
        int_type overflow(int_type Character) override
        {
            if (traits_type::eq_int_type(Character, traits_type::eof()))
                return traits_type::not_eof(Character);
            const char Byte = traits_type::to_char_type(Character);
            return ::write(Fd, &Byte, 1) == 1 ? Character : traits_type::eof();
        }

        std::streamsize xsputn(const char* Data, std::streamsize Size) override
        {
            return ::write(Fd, Data, static_cast<std::size_t>(Size));
        }

    private:
        int Fd;
    };
}

int main()
{
    using namespace AgentEngine;

    {
        CommandRegistry Registry;
        Expect(static_cast<bool>(Registry.Add(MakeEcho())), "echo registers");
        Expect(static_cast<bool>(Registry.Add(MakeFail("fail", FailNope, FailNopeJson))), "fail registers");
        Expect(static_cast<bool>(Registry.Add(MakeFail("reject", FailReject, FailRejectJson))), "reject registers");

        const std::string Input = Frame(Request(1, "initialize",
                                                R"({"capabilities":{},"clientInfo":{"name":"test","version":"0"},"protocolVersion":"2024-11-05"})")) +
                                  Frame(R"({"jsonrpc":"2.0","method":"notifications/initialized"})") +
                                  Frame(Request(2, "ping", "{}")) +
                                  Frame(Request(3, "tools/list", "{}")) +
                                  Frame(Request(4, "tools/call", R"({"arguments":{"Text":"hi"},"name":"demo_echo"})")) +
                                  Frame(Request(5, "tools/call", R"({"arguments":{},"name":"demo_fail"})")) +
                                  Frame(Request(6, "tools/call", R"({"arguments":{},"name":"demo_reject"})")) +
                                  Frame(Request(7, "tools/call", R"({"arguments":{},"name":"missing_tool"})")) +
                                  Frame(Request(8, "initialize", R"({"protocolVersion":"1999-01-01"})"));
        std::istringstream In(Input);
        std::ostringstream Out;
        Expect(RunMcpStdio(In, Out, Registry) == 0, "stdio reaches EOF");
        auto Frames = FFrameCodec(EFrameFormat::ContentLength).Feed(Out.str());
        Expect(Frames.has_value(), "stdio frames decode");
        Expect(Frames && Frames->size() == 8, "notification does not produce a response");
        if (Frames && Frames->size() == 8)
        {
            std::vector<const FJsonValue::Object*> ById(9, nullptr);
            std::vector<FJsonValue> Parsed;
            Parsed.reserve(Frames->size());
            for (const std::string& Message : *Frames)
            {
                auto Value = FJsonValue::Parse(Message);
                Expect(Value && Value->IsObject(), "response is an object");
                if (!Value || !Value->IsObject())
                    continue;
                Parsed.push_back(std::move(*Value));
                const FJsonValue::Object& Object = Parsed.back().AsObject();
                Expect(Field(Object, "jsonrpc") && Field(Object, "jsonrpc")->AsString() == "2.0", "jsonrpc version");
                const FJsonValue* Id = Field(Object, "id");
                Expect(Id && Id->IsInteger(), "response id");
                if (Id && Id->IsInteger() && Id->AsInteger() >= 1 && Id->AsInteger() <= 8)
                    ById[static_cast<std::size_t>(Id->AsInteger())] = &Object;
            }
            Expect(ById[1] && Field(*ById[1], "result"), "initialize result");
            if (ById[1] && Field(*ById[1], "result") && Field(*ById[1], "result")->IsObject())
            {
                const auto& Result = Field(*ById[1], "result")->AsObject();
                Expect(Field(Result, "protocolVersion") && Field(Result, "protocolVersion")->AsString() == "2024-11-05",
                       "protocol version echoed");
                Expect(Field(Result, "capabilities") && Field(Result, "capabilities")->IsObject() &&
                           Field(Result, "capabilities")->AsObject().count("tools") == 1 &&
                           Field(Result, "capabilities")->AsObject().at("tools").IsObject(),
                       "capabilities.tools");
                Expect(Field(Result, "serverInfo") && Field(Result, "serverInfo")->IsObject() &&
                           Field(Result, "serverInfo")->AsObject().at("name").AsString() == "AgentEngine" &&
                           !Field(Result, "serverInfo")->AsObject().at("version").AsString().empty(),
                       "serverInfo");
            }
            Expect(ById[2] && Field(*ById[2], "result") && Field(*ById[2], "result")->IsObject() &&
                       Field(*ById[2], "result")->AsObject().empty(),
                   "ping is an empty object");
            Expect(ById[3] && Field(*ById[3], "result"), "tools/list result");
            if (ById[3] && Field(*ById[3], "result") && Field(*ById[3], "result")->IsObject())
            {
                const FJsonValue* Tools = Field(Field(*ById[3], "result")->AsObject(), "tools");
                Expect(Tools && Tools->IsArray() && Tools->AsArray().size() == 3, "three tools");
                if (Tools && Tools->IsArray() && Tools->AsArray().size() == 3)
                {
                    Expect(Tools->AsArray()[0].AsObject().at("name").AsString() == "demo_echo", "tool demo_echo");
                    Expect(Tools->AsArray()[1].AsObject().at("name").AsString() == "demo_fail", "tool demo_fail");
                    Expect(Tools->AsArray()[2].AsObject().at("name").AsString() == "demo_reject", "tool demo_reject");
                    Expect(Tools->AsArray()[0].AsObject().at("inputSchema").AsObject().at("type").AsString() == "object",
                           "inputSchema");
                }
            }
            auto CheckCall = [&](int Id, bool bError, const char* Code, const char* Parameter, const char* Text) {
                Expect(ById[Id] && Field(*ById[Id], "result") && !Field(*ById[Id], "error"), "tool call is a JSON-RPC success");
                if (!ById[Id] || !Field(*ById[Id], "result") || !Field(*ById[Id], "result")->IsObject())
                    return;
                const auto& Result = Field(*ById[Id], "result")->AsObject();
                Expect(Field(Result, "isError") && Field(Result, "isError")->IsBoolean() &&
                           Field(Result, "isError")->AsBoolean() == bError,
                       bError ? "business failure sets isError" : "success clears isError");
                const FJsonValue* Content = Field(Result, "content");
                Expect(Content && Content->IsArray() && Content->AsArray().size() == 1 &&
                           Content->AsArray()[0].AsObject().at("type").AsString() == "text" &&
                           Content->AsArray()[0].AsObject().at("text").AsString() == Text,
                       "content text is JSON");
                if (Text[0] == '{')
                    Expect(Field(Result, "structuredContent") != nullptr, "structuredContent for object payloads");
                else
                    Expect(Field(Result, "structuredContent") == nullptr, "structuredContent omitted for scalar payloads");
                const FJsonValue* Error = Field(Result, "error");
                if (!bError)
                {
                    Expect(Error == nullptr, "success omits error");
                    return;
                }
                Expect(Error && Error->IsObject() && Error->AsObject().at("code").AsString() == Code, "error.code");
                if (Parameter == nullptr)
                    Expect(Error && Error->AsObject().find("parameter") == Error->AsObject().end(), "parameter omitted");
                else
                    Expect(Error && Error->AsObject().at("parameter").AsString() == Parameter, "error.parameter");
            };
            CheckCall(4, false, nullptr, nullptr, "\"hi\"");
            CheckCall(5, true, "COMMAND_FAILED", nullptr, R"({"code":"COMMAND_FAILED","message":"nope"})");
            CheckCall(6, true, "INVALID_VALUE", "--text",
                      R"({"code":"INVALID_VALUE","message":"bad value","parameter":"--text"})");
            Expect(ById[7] && Field(*ById[7], "error") && !Field(*ById[7], "result"), "unknown tool is a transport error");
            if (ById[7] && Field(*ById[7], "error"))
            {
                Expect(Field(*ById[7], "error")->AsObject().at("code").AsInteger() ==
                           static_cast<std::int64_t>(EJsonRpcError::InvalidParams),
                       "unknown tool InvalidParams");
                Expect(Field(*ById[7], "error")->AsObject().at("message").AsString() == "Unknown tool", "unknown tool message");
            }
            Expect(ById[8] && Field(*ById[8], "result") &&
                       Field(*ById[8], "result")->AsObject().at("protocolVersion").AsString() == "2025-06-18",
                   "unknown protocol version negotiates to the latest supported version");
        }
    }

    {
        CommandRegistry Registry;
        Expect(static_cast<bool>(Registry.Add(MakeEcho())), "ndjson echo registers");
        const std::string Ndjson =
            Request(1, "initialize", R"({"capabilities":{},"clientInfo":{"name":"test","version":"0"},"protocolVersion":"2025-06-18"})") + "\n" +
            Request(2, "tools/list", "{}") + "\n";
        std::istringstream In(Ndjson);
        std::ostringstream Out;
        Expect(RunMcpStdio(In, Out, Registry) == 0, "ndjson stdio reaches EOF");
        auto Frames = FFrameCodec(EFrameFormat::Ndjson).Feed(Out.str());
        Expect(Frames && Frames->size() == 2, "ndjson produces one response per line");
        if (Frames && Frames->size() == 2)
            Expect((*Frames)[0].find("\"protocolVersion\":\"2025-06-18\"") != std::string::npos,
                   "ndjson initialize response");
    }

    {
        CommandRegistry Registry;
        Expect(static_cast<bool>(Registry.Add(MakeEcho())), "malformed echo registers");
        const std::string Input = std::string("not-json\n") +
            Request(1, "initialize",
                    R"({"capabilities":{},"clientInfo":{"name":"test","version":"0"},"protocolVersion":"2025-06-18"})") + "\n";
        std::istringstream In(Input);
        std::ostringstream Out;
        Expect(RunMcpStdio(In, Out, Registry) == 0, "malformed line does not stop the loop");
        auto Frames = FFrameCodec(EFrameFormat::Ndjson).Feed(Out.str());
        Expect(Frames && Frames->size() == 2, "malformed line responds and later frames continue");
        if (Frames && !Frames->empty())
        {
            auto Parsed = FJsonValue::Parse((*Frames)[0]);
            Expect(Parsed && Parsed->IsObject() && Field(Parsed->AsObject(), "error") != nullptr,
                   "malformed line produces an error response");
        }
    }

    {
        CommandRegistry Registry;
        Expect(static_cast<bool>(Registry.Add(MakeEcho())), "half-frame echo registers");
        std::istringstream TruncatedBody("Content-Length: 100\r\n\r\n{\"jsonrpc\":");
        std::ostringstream Out;
        Expect(RunMcpStdio(TruncatedBody, Out, Registry) == 1, "truncated content-length body fails");
        std::istringstream TruncatedHeader("Content-Length: 10\r\n");
        Expect(RunMcpStdio(TruncatedHeader, Out, Registry) == 1, "truncated content-length header fails");
    }

    {
        CommandRegistry Registry;
        Expect(static_cast<bool>(Registry.Add(MakeEcho())), "pipe echo registers");
        int Input[2] = {-1, -1};
        int Output[2] = {-1, -1};
        Expect(::pipe(Input) == 0 && ::pipe(Output) == 0, "create stdio pipes");
        if (Input[0] >= 0 && Output[0] >= 0)
        {
            FPipeInputBuf InputBuffer(Input[0]);
            FPipeOutputBuf OutputBuffer(Output[1]);
            std::istream PipeIn(&InputBuffer);
            std::ostream PipeOut(&OutputBuffer);
            int Exit = -1;
            std::thread Server([&] { Exit = RunMcpStdio(PipeIn, PipeOut, Registry); });
            const std::string Line = Request(1, "initialize",
                                             R"({"capabilities":{},"clientInfo":{"name":"pipe","version":"0"},"protocolVersion":"2025-06-18"})") + "\n";
            Expect(::write(Input[1], Line.data(), Line.size()) == static_cast<ssize_t>(Line.size()),
                   "write one interactive request without closing stdin");
            pollfd Ready{Output[0], POLLIN, 0};
            const int Polled = ::poll(&Ready, 1, 2000);
            Expect(Polled == 1, "interactive pipe responds without waiting for 4096 bytes or EOF");
            char Buffer[4096];
            std::string Response;
            if (Polled == 1)
            {
                const ssize_t Count = ::read(Output[0], Buffer, sizeof(Buffer));
                if (Count > 0)
                    Response.assign(Buffer, static_cast<std::size_t>(Count));
            }
            Expect(Response.find("\"result\"") != std::string::npos, "interactive response contains result");
            ::close(Input[1]);
            Input[1] = -1;
            Server.join();
            Expect(Exit == 0, "interactive server exits 0 on EOF");
        }
        if (Input[0] >= 0) ::close(Input[0]);
        if (Input[1] >= 0) ::close(Input[1]);
        if (Output[0] >= 0) ::close(Output[0]);
        if (Output[1] >= 0) ::close(Output[1]);
    }

    {
        CommandRegistry Registry;
        Command First = MakeEcho();
        First.Category = "a";
        First.Name = "b_c";
        Command Second = MakeEcho();
        Second.Category = "a_b";
        Second.Name = "c";
        Expect(static_cast<bool>(Registry.Add(First)), "first alias registers");
        Expect(static_cast<bool>(Registry.Add(Second)), "second alias registers");
        FJsonRpcRouter Router;
        auto Registered = RegisterMcpServer(Router, Registry);
        Expect(!Registered.has_value(), "duplicate tool name fails at registration");
        if (!Registered)
            Expect(Registered.error().find("Duplicate MCP tool a_b_c") != std::string::npos, "duplicate message");
    }

    {
        CommandRegistry Registry;
        Command Bad = MakeEcho();
        Bad.Category = "bad name";
        Bad.Name = "x";
        Expect(static_cast<bool>(Registry.Add(std::move(Bad))), "odd command registers");
        FJsonRpcRouter Router;
        auto Registered = RegisterMcpServer(Router, Registry);
        Expect(!Registered.has_value(), "illegal tool name fails at registration");
    }

    {
        CommandRegistry Registry;
        Expect(static_cast<bool>(Registry.Add(MakeEcho())), "rpc echo registers");
        int ExecutorCalls = 0;
        FCommandExecutor Executor = [&](std::function<void()> Work) {
            ++ExecutorCalls;
            Work();
        };
        FJsonRpcRouter Router;
        RegisterCommandRpc(Router, Registry, &Executor);
        auto Handshake = Router.Dispatch(Request(1, "agent.handshake", ""));
        Expect(Handshake.has_value(), "handshake responds");
        if (Handshake)
        {
            auto Parsed = FJsonValue::Parse(*Handshake);
            Expect(Parsed && Parsed->AsObject().at("result").AsObject().at("protocol").AsString() == CommandRpcProtocolName,
                   "handshake protocol");
            Expect(Parsed && Parsed->AsObject().at("result").AsObject().at("schemaVersion").AsInteger() == 1,
                   "handshake schemaVersion");
            Expect(Parsed && Parsed->AsObject().at("result").AsObject().at("pid").AsInteger() > 0, "handshake pid");
        }
        auto Ping = Router.Dispatch(Request(2, "agent.ping", ""));
        Expect(Ping && Ping->find("\"ok\":true") != std::string::npos, "ping ok");
        Expect(ExecutorCalls == 2, "executor runs the handler and does not add another lock");

        auto Unknown = Router.Dispatch(Request(3, "commands.help", R"({"category":"demo","name":"missing"})"));
        Expect(Unknown.has_value(), "unknown help responds");
        if (Unknown)
        {
            auto Parsed = FJsonValue::Parse(*Unknown);
            const auto& Error = Parsed->AsObject().at("error").AsObject();
            Expect(Error.at("code").AsInteger() == static_cast<std::int64_t>(EJsonRpcError::InvalidParams),
                   "unknown command is InvalidParams");
            Expect(Error.at("data").AsObject().at("code").AsString() == "UNKNOWN_COMMAND", "unknown command data code");
            Expect(Error.at("data").AsObject().at("exitCode").AsInteger() == 3, "unknown command exit");
            auto Restored = ParseCommandFailure(Error.at("message").AsString());
            Expect(Restored && Restored->Code == "UNKNOWN_COMMAND" && Restored->ExitCode == 3, "failure message round-trips");
        }

        FJsonValue::Object RunParams;
        FJsonValue::Array Args;
        Args.emplace_back(std::string("demo"));
        Args.emplace_back(std::string("echo"));
        Args.emplace_back(std::string("--text"));
        Args.emplace_back(std::string("hi"));
        RunParams.emplace("arguments", FJsonValue(std::move(Args)));
        const FJsonValue RunValue(std::move(RunParams));
        std::ostringstream LocalOut;
        std::ostringstream LocalErr;
        const std::vector<std::string_view> LocalArgs{"demo", "echo", "--text", "hi"};
        const int LocalExit = Registry.Run(LocalArgs, {}, LocalOut, LocalErr);
        auto Remote = Router.Dispatch(Request(4, "commands.run", RunValue.Serialize()));
        Expect(Remote.has_value(), "commands.run responds");
        if (Remote)
        {
            auto Parsed = FJsonValue::Parse(*Remote);
            const auto& Result = Parsed->AsObject().at("result").AsObject();
            Expect(Result.at("exitCode").AsInteger() == LocalExit, "commands.run exit matches Run");
            Expect(Result.at("stdout").AsString() == LocalOut.str(), "commands.run stdout matches Run");
            Expect(Result.at("stderr").AsString() == LocalErr.str(), "commands.run stderr matches Run");
        }
    }

    return Failures == 0 ? 0 : 1;
}
