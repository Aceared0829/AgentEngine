#include <AgentEngine/IPC/LocalIpc.h>
#include <AgentEngine/Protocol/Framing.h>
#include <AgentEngine/Protocol/JsonRpc.h>

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <thread>
#include <vector>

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

    const char* ErrorName(AgentEngine::ELocalIpcError Code)
    {
        using AgentEngine::ELocalIpcError;
        switch (Code)
        {
            case ELocalIpcError::EndpointAlreadyInUse: return "EndpointAlreadyInUse";
            case ELocalIpcError::Unavailable: return "Unavailable";
            case ELocalIpcError::Timeout: return "Timeout";
            case ELocalIpcError::Protocol: return "Protocol";
            case ELocalIpcError::FrameTooLarge: return "FrameTooLarge";
            case ELocalIpcError::Io: return "Io";
            case ELocalIpcError::AmbiguousInstance: return "AmbiguousInstance";
            case ELocalIpcError::NotFound: return "NotFound";
            case ELocalIpcError::PathTooLong: return "PathTooLong";
            case ELocalIpcError::Permission: return "Permission";
        }
        return "Unknown";
    }

    void ExpectError(const AgentEngine::FLocalIpcError& Error, AgentEngine::ELocalIpcError Code, const char* Message)
    {
        if (Error.Code == Code)
            return;
        ++Failures;
        std::fprintf(stderr, "FAIL: %s (got %s: %s)\n", Message, ErrorName(Error.Code), Error.Message.c_str());
    }

    std::optional<std::string> ReplyTrue(std::string_view Message)
    {
        auto Parsed = AgentEngine::FJsonValue::Parse(Message);
        if (!Parsed || !Parsed->IsObject())
            return std::nullopt;
        const auto Id = Parsed->AsObject().find("id");
        if (Id == Parsed->AsObject().end())
            return std::nullopt;
        AgentEngine::FJsonValue::Object Response;
        Response.emplace("id", Id->second);
        Response.emplace("jsonrpc", AgentEngine::FJsonValue("2.0"));
        Response.emplace("result", AgentEngine::FJsonValue(true));
        return AgentEngine::FJsonValue(std::move(Response)).Serialize();
    }

    bool MakeZombieSocket(const std::string& Path)
    {
        const int Fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (Fd < 0)
            return false;
        sockaddr_un Address{};
        Address.sun_family = AF_UNIX;
        if (Path.size() >= sizeof(Address.sun_path))
        {
            ::close(Fd);
            return false;
        }
        std::memcpy(Address.sun_path, Path.data(), Path.size());
        const bool bBound = ::bind(Fd, reinterpret_cast<sockaddr*>(&Address), sizeof(Address)) == 0 &&
            ::listen(Fd, 1) == 0;
        ::close(Fd);
        return bBound;
    }

    pid_t DeadPid()
    {
        const pid_t Pid = ::fork();
        if (Pid == 0)
            _exit(0);
        if (Pid > 0)
        {
            int Status = 0;
            ::waitpid(Pid, &Status, 0);
            if (::kill(Pid, 0) != 0)
                return Pid;
        }
        for (pid_t Candidate = 2; Candidate < 200000; ++Candidate)
        {
            if (::kill(Candidate, 0) != 0 && errno == ESRCH)
                return Candidate;
        }
        return -1;
    }
}

int main()
{
    using namespace AgentEngine;
    namespace fs = std::filesystem;

    const fs::path Root = fs::temp_directory_path() /
        ("agentengine-ipc-" + std::to_string(::getpid()) + "-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(Root);
    struct FCleanup
    {
        fs::path Path;
        ~FCleanup()
        {
            std::error_code Error;
            fs::remove_all(Path, Error);
        }
    } Cleanup{Root};

    const fs::path Runtime = Root / "runtime";
    fs::create_directories(Runtime);

    {
        FLocalIpcServerOptions Options;
        Options.InstanceName = "alpha";
        Options.RuntimeDirectory = Runtime;
        Options.SocketPath = (Root / "alpha.sock").string();
        Options.Handler = [](std::string_view Message) { return ReplyTrue(Message); };
        auto Started = std::chrono::steady_clock::now();
        auto Server = FLocalIpcServer::Start(std::move(Options));
        Expect(Server.has_value(), "server starts");
        if (!Server)
        {
            std::fprintf(stderr, "  start: %s\n", Server.error().Message.c_str());
            return 1;
        }
        Expect(Server->InstanceName() == "alpha", "instance name is retained");
        Expect(Server->SocketPath() == (Root / "alpha.sock").string(), "explicit socket path is retained");

        struct stat Directory{};
        struct stat SocketStatus{};
        struct stat Meta{};
        Expect(::stat(Runtime.c_str(), &Directory) == 0, "runtime directory exists");
        Expect((Directory.st_mode & 0777) == 0700, "runtime directory is 0700");
        Expect(::lstat(Server->SocketPath().c_str(), &SocketStatus) == 0, "socket exists");
        Expect(S_ISSOCK(SocketStatus.st_mode), "path is a socket");
        Expect((SocketStatus.st_mode & 0777) == 0600, "socket is 0600");
        Expect(::stat(Server->MetadataPath().c_str(), &Meta) == 0, "metadata exists");
        Expect((Meta.st_mode & 0777) == 0600, "metadata is 0600");

        std::ifstream MetaFile(Server->MetadataPath());
        std::string MetaText((std::istreambuf_iterator<char>(MetaFile)), std::istreambuf_iterator<char>());
        auto Parsed = FJsonValue::Parse(MetaText);
        Expect(Parsed && Parsed->IsObject(), "metadata is JSON");
        if (Parsed)
        {
            const auto& Object = Parsed->AsObject();
            Expect(Object.at("schemaVersion").AsInteger() == 1, "schemaVersion is 1");
            Expect(Object.at("name").AsString() == "alpha", "metadata name");
            Expect(Object.at("socket").AsString() == Server->SocketPath(), "metadata socket");
            Expect(Object.at("pid").AsInteger() == ::getpid(), "metadata pid");
        }

        const ino_t LiveInode = SocketStatus.st_ino;
        FLocalIpcServerOptions Again = {};
        Again.InstanceName = "alpha";
        Again.RuntimeDirectory = Runtime;
        Again.SocketPath = Server->SocketPath();
        Again.Handler = [](std::string_view Message) { return ReplyTrue(Message); };
        auto Second = FLocalIpcServer::Start(std::move(Again));
        Expect(!Second.has_value(), "live endpoint is rejected");
        if (!Second)
            ExpectError(Second.error(), ELocalIpcError::EndpointAlreadyInUse, "live endpoint code");
        struct stat After{};
        Expect(::lstat(Server->SocketPath().c_str(), &After) == 0 && After.st_ino == LiveInode,
               "live socket inode is unchanged");

        auto Client = FLocalIpcClient::Connect(Server->SocketPath(), std::chrono::milliseconds(1000));
        Expect(Client.has_value(), "client connects");
        if (Client)
        {
            auto First = Client->Call("ping", nullptr);
            auto SecondCall = Client->Call("ping", nullptr);
            Expect(First && First->IsBoolean() && First->AsBoolean(), "first call returns true");
            Expect(SecondCall && SecondCall->IsBoolean() && SecondCall->AsBoolean(), "second call reuses the connection");
        }

        const fs::path Keeper = Runtime / "keep.txt";
        std::ofstream(Keeper) << "keep";
        const fs::path MetaPath = Server->MetadataPath();
        const std::string SocketPath = Server->SocketPath();
        Server->Stop();
        Expect(!fs::exists(SocketPath), "Stop removes the socket it created");
        Expect(!fs::exists(MetaPath), "Stop removes the metadata it created");
        Expect(fs::exists(Runtime) && fs::exists(Keeper), "Stop leaves the runtime directory and unrelated files");
        if (Client)
        {
            auto AfterStop = Client->Call("ping", nullptr, std::chrono::milliseconds(500));
            Expect(!AfterStop.has_value(), "call after Stop fails");
            if (!AfterStop)
                Expect(AfterStop.error().Code == ELocalIpcError::Io || AfterStop.error().Code == ELocalIpcError::Unavailable,
                       "call after Stop is an I/O failure");
        }
        auto Reconnect = FLocalIpcClient::Connect(SocketPath, std::chrono::milliseconds(200));
        Expect(!Reconnect.has_value(), "connect after Stop fails");
        const auto Stopped = std::chrono::steady_clock::now() - Started;
        Expect(Stopped < std::chrono::seconds(3), "idle stop returns promptly");
    }

    {
        const std::string ZombiePath = (Root / "zombie.sock").string();
        Expect(MakeZombieSocket(ZombiePath), "zombie socket is created");
        FLocalIpcServerOptions Options;
        Options.InstanceName = "zombie";
        Options.RuntimeDirectory = Runtime;
        Options.SocketPath = ZombiePath;
        Options.Handler = [](std::string_view Message) { return ReplyTrue(Message); };
        auto Server = FLocalIpcServer::Start(std::move(Options));
        Expect(Server.has_value(), "stale socket is replaced");
        if (!Server)
            std::fprintf(stderr, "  zombie start: %s\n", Server.error().Message.c_str());
        if (Server)
        {
            auto Client = FLocalIpcClient::Connect(Server->SocketPath(), std::chrono::milliseconds(1000));
            Expect(Client.has_value(), "client connects to replaced socket");
            if (Client)
            {
                auto Result = Client->Call("ping", nullptr);
                Expect(Result && Result->IsBoolean() && Result->AsBoolean(), "replaced socket serves calls");
            }
        }
    }

    {
        const fs::path Blocker = Root / "not-a-socket";
        std::ofstream(Blocker) << "keep";
        FLocalIpcServerOptions Options;
        Options.InstanceName = "blocked";
        Options.RuntimeDirectory = Runtime;
        Options.SocketPath = Blocker.string();
        Options.Handler = [](std::string_view Message) { return ReplyTrue(Message); };
        auto Server = FLocalIpcServer::Start(std::move(Options));
        Expect(!Server.has_value(), "non-socket path is rejected");
        std::ifstream Kept(Blocker);
        std::string Text;
        Kept >> Text;
        Expect(Text == "keep", "non-socket path is not unlinked");
    }

    {
        FLocalIpcServerOptions Relative;
        Relative.InstanceName = "relative";
        Relative.RuntimeDirectory = Runtime;
        Relative.SocketPath = "relative.sock";
        Relative.Handler = [](std::string_view Message) { return ReplyTrue(Message); };
        auto RelativeServer = FLocalIpcServer::Start(std::move(Relative));
        Expect(!RelativeServer.has_value(), "relative SocketPath is rejected");
        if (!RelativeServer)
            ExpectError(RelativeServer.error(), ELocalIpcError::Protocol, "relative SocketPath code");

        std::string LongPath = "/tmp/";
        LongPath.append(sizeof(sockaddr_un{}.sun_path) + 8, 'a');
        FLocalIpcServerOptions LongOptions;
        LongOptions.InstanceName = "long";
        LongOptions.RuntimeDirectory = Runtime;
        LongOptions.SocketPath = LongPath;
        LongOptions.Handler = [](std::string_view Message) { return ReplyTrue(Message); };
        auto LongServer = FLocalIpcServer::Start(std::move(LongOptions));
        Expect(!LongServer.has_value(), "overlong socket path is rejected");
        if (!LongServer)
            ExpectError(LongServer.error(), ELocalIpcError::PathTooLong, "overlong socket path code");
    }

    {
        std::atomic<int> Inside{0};
        std::atomic<bool> bOverlapped{false};
        FLocalIpcServerOptions Options;
        Options.InstanceName = "serial";
        Options.RuntimeDirectory = Runtime;
        Options.SocketPath = (Root / "serial.sock").string();
        Options.bSerializeCommands = true;
        Options.Handler = [&](std::string_view Message) {
            const int Now = Inside.fetch_add(1) + 1;
            if (Now > 1)
                bOverlapped.store(true);
            for (int Step = 0; Step < 40 && !bOverlapped.load(); ++Step)
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            Inside.fetch_sub(1);
            return ReplyTrue(Message);
        };
        auto Server = FLocalIpcServer::Start(std::move(Options));
        Expect(Server.has_value(), "serializing server starts");
        if (Server)
        {
            constexpr int Clients = 4;
            std::atomic<int> Ready{0};
            std::atomic<bool> bGo{false};
            std::atomic<int> Ok{0};
            std::vector<std::thread> Threads;
            for (int Index = 0; Index < Clients; ++Index)
            {
                Threads.emplace_back([&] {
                    auto Client = FLocalIpcClient::Connect(Server->SocketPath(), std::chrono::milliseconds(1000));
                    if (!Client)
                        return;
                    Ready.fetch_add(1);
                    while (!bGo.load())
                        std::this_thread::yield();
                    auto Result = Client->Call("ping", nullptr, std::chrono::milliseconds(3000));
                    if (Result && Result->IsBoolean() && Result->AsBoolean())
                        Ok.fetch_add(1);
                });
            }
            const auto ReadyDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (Ready.load() < Clients && std::chrono::steady_clock::now() < ReadyDeadline)
                std::this_thread::yield();
            bGo.store(true);
            for (std::thread& Thread : Threads)
                Thread.join();
            Expect(Ok.load() == Clients, "serialized clients all succeed");
            Expect(!bOverlapped.load(), "default mutex keeps handlers from overlapping");
        }
    }

    {
        std::atomic<int> Inside{0};
        std::atomic<bool> bOverlapped{false};
        FLocalIpcServerOptions Options;
        Options.InstanceName = "parallel";
        Options.RuntimeDirectory = Runtime;
        Options.SocketPath = (Root / "parallel.sock").string();
        Options.bSerializeCommands = false;
        Options.Handler = [&](std::string_view Message) {
            const int Now = Inside.fetch_add(1) + 1;
            if (Now > 1)
                bOverlapped.store(true);
            for (int Step = 0; Step < 40 && !bOverlapped.load(); ++Step)
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            Inside.fetch_sub(1);
            return ReplyTrue(Message);
        };
        auto Server = FLocalIpcServer::Start(std::move(Options));
        Expect(Server.has_value(), "concurrent server starts");
        if (Server)
        {
            std::atomic<int> Ready{0};
            std::atomic<bool> bGo{false};
            std::vector<std::thread> Threads;
            for (int Index = 0; Index < 2; ++Index)
            {
                Threads.emplace_back([&] {
                    auto Client = FLocalIpcClient::Connect(Server->SocketPath(), std::chrono::milliseconds(1000));
                    if (!Client)
                        return;
                    Ready.fetch_add(1);
                    while (!bGo.load())
                        std::this_thread::yield();
                    (void)Client->Call("ping", nullptr, std::chrono::milliseconds(3000));
                });
            }
            const auto ReadyDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (Ready.load() < 2 && std::chrono::steady_clock::now() < ReadyDeadline)
                std::this_thread::yield();
            bGo.store(true);
            for (std::thread& Thread : Threads)
                Thread.join();
            Expect(bOverlapped.load(), "bSerializeCommands false allows overlapping handlers");
        }
    }

    {
        std::atomic<bool> bOnExecutor{false};
        FLocalIpcServerOptions Options;
        Options.InstanceName = "executor";
        Options.RuntimeDirectory = Runtime;
        Options.SocketPath = (Root / "executor.sock").string();
        Options.Executor = [&](std::function<void()> Work) {
            bOnExecutor.store(true);
            Work();
        };
        Options.Handler = [](std::string_view Message) { return ReplyTrue(Message); };
        auto Server = FLocalIpcServer::Start(std::move(Options));
        Expect(Server.has_value(), "executor server starts");
        if (Server)
        {
            auto Client = FLocalIpcClient::Connect(Server->SocketPath(), std::chrono::milliseconds(1000));
            Expect(Client.has_value(), "executor client connects");
            if (Client)
            {
                auto Result = Client->Call("ping", nullptr);
                Expect(Result && Result->IsBoolean() && Result->AsBoolean(), "executor call succeeds");
            }
            Expect(bOnExecutor.load(), "injected executor runs the handler");
        }
    }

    {
        FLocalIpcServerOptions Options;
        Options.InstanceName = "slow";
        Options.RuntimeDirectory = Runtime;
        Options.SocketPath = (Root / "slow.sock").string();
        Options.Handler = [](std::string_view Message) {
            std::this_thread::sleep_for(std::chrono::milliseconds(400));
            return ReplyTrue(Message);
        };
        auto Server = FLocalIpcServer::Start(std::move(Options));
        Expect(Server.has_value(), "slow server starts");
        if (Server)
        {
            auto Client = FLocalIpcClient::Connect(Server->SocketPath(), std::chrono::milliseconds(1000));
            Expect(Client.has_value(), "timeout client connects");
            if (Client)
            {
                const auto Began = std::chrono::steady_clock::now();
                auto Result = Client->Call("ping", nullptr, std::chrono::milliseconds(100));
                const auto Elapsed = std::chrono::steady_clock::now() - Began;
                Expect(!Result.has_value(), "short call times out");
                if (!Result)
                    ExpectError(Result.error(), ELocalIpcError::Timeout, "timeout code");
                Expect(Elapsed < std::chrono::milliseconds(1000), "timeout returns before the handler finishes");
            }
        }
    }

    {
        FJsonRpcRouter Router;
        Router.Add("add", [](const FJsonValue* Params) -> std::expected<FJsonValue, FJsonRpcError> {
            if (Params == nullptr || !Params->IsArray() || Params->AsArray().size() != 2)
                return std::unexpected(FJsonRpcError{static_cast<int>(EJsonRpcError::InvalidParams), "Invalid params", std::nullopt});
            return FJsonValue(Params->AsArray()[0].AsInteger() + Params->AsArray()[1].AsInteger());
        });
        FLocalIpcServerOptions Options;
        Options.InstanceName = "rpc";
        Options.RuntimeDirectory = Runtime;
        Options.SocketPath = (Root / "rpc.sock").string();
        Options.Handler = [&Router](std::string_view Message) { return Router.Dispatch(Message); };
        auto Server = FLocalIpcServer::Start(Options);
        Expect(Server.has_value(), "router server starts");
        if (Server)
        {
            auto Client = FLocalIpcClient::Connect(Server->SocketPath(), std::chrono::milliseconds(1000));
            Expect(Client.has_value(), "router client connects");
            if (Client)
            {
                FJsonValue::Array Params;
                Params.emplace_back(2);
                Params.emplace_back(3);
                FJsonValue ParamsValue(std::move(Params));
                auto Sum = Client->Call("add", &ParamsValue);
                Expect(Sum && Sum->IsInteger() && Sum->AsInteger() == 5, "IPC carries a JSON-RPC result");

                FJsonValue::Object Oversized;
                Oversized.emplace("Text", FJsonValue(std::string(AgentEngine::DefaultMaxFrameBytes, 'x')));
                FJsonValue OversizedValue(std::move(Oversized));
                auto TooLarge = Client->Call("add", &OversizedValue);
                Expect(!TooLarge.has_value(), "oversized request is rejected locally");
                if (!TooLarge)
                    ExpectError(TooLarge.error(), ELocalIpcError::FrameTooLarge, "oversized request code");
                auto Reused = Client->Call("add", &ParamsValue);
                Expect(Reused && Reused->IsInteger() && Reused->AsInteger() == 5,
                       "local frame-too-large error keeps the connection reusable");

                auto Missing = Client->Call("missing", nullptr);
                Expect(!Missing.has_value(), "unknown method becomes a client error");
                if (!Missing)
                    ExpectError(Missing.error(), ELocalIpcError::Protocol, "unknown method code");
            }
        }

        FLocalIpcServerOptions Other = Options;
        Other.InstanceName = "rpc-b";
        Other.SocketPath = (Root / "rpc-b.sock").string();
        Other.Handler = [](std::string_view Message) { return ReplyTrue(Message); };
        auto Second = FLocalIpcServer::Start(std::move(Other));
        Expect(Second.has_value(), "second instance starts");
        if (Server && Second)
        {
            FLocalIpcResolveRequest Ambiguous;
            Ambiguous.RuntimeDirectory = Runtime;
            auto Found = ResolveInstanceSocket(Ambiguous);
            Expect(!Found.has_value(), "two live instances are ambiguous");
            if (!Found)
                ExpectError(Found.error(), ELocalIpcError::AmbiguousInstance, "ambiguous code");

            FLocalIpcResolveRequest ByName;
            ByName.RuntimeDirectory = Runtime;
            ByName.InstanceName = "rpc";
            auto Named = ResolveInstanceSocket(ByName);
            Expect(Named && *Named == Server->SocketPath(), "--instance selects the named socket");

            FLocalIpcResolveRequest Explicit;
            Explicit.RuntimeDirectory = Runtime;
            Explicit.ConnectPath = "/explicit/path.sock";
            Explicit.Endpoint = "/endpoint/path.sock";
            Explicit.InstanceName = "rpc";
            auto ConnectPath = ResolveInstanceSocket(Explicit);
            Expect(ConnectPath && *ConnectPath == "/explicit/path.sock", "--connect wins over endpoint and instance");

            Explicit.ConnectPath.reset();
            auto Endpoint = ResolveInstanceSocket(Explicit);
            Expect(Endpoint && *Endpoint == "/endpoint/path.sock", "AGENT_ENGINE_ENDPOINT wins over --instance");

            const fs::path DeadFile = Runtime / "dead.instance.json";
            const pid_t Dead = DeadPid();
            {
                FJsonValue::Object Meta;
                Meta.emplace("name", FJsonValue("dead"));
                Meta.emplace("pid", FJsonValue(static_cast<std::int64_t>(Dead)));
                Meta.emplace("schemaVersion", FJsonValue(std::int64_t{1}));
                Meta.emplace("socket", FJsonValue("/tmp/agentengine-dead-socket"));
                std::ofstream(DeadFile) << FJsonValue(std::move(Meta)).Serialize();
            }
            Second->Stop();
            FLocalIpcResolveRequest Scan;
            Scan.RuntimeDirectory = Runtime;
            auto Unique = ResolveInstanceSocket(Scan);
            Expect(Unique && *Unique == Server->SocketPath(), "dead metadata is ignored and the live instance remains");
            Expect(fs::exists(DeadFile), "resolve does not delete dead metadata");
            Server->Stop();
            auto None = ResolveInstanceSocket(Scan);
            Expect(!None.has_value(), "no live instance is NotFound");
            if (!None)
                ExpectError(None.error(), ELocalIpcError::NotFound, "empty scan code");
            Expect(fs::exists(DeadFile), "NotFound scan still does not delete dead metadata");
        }
    }

    {
        const fs::path HostileRuntime = Root / "hostile-runtime";
        fs::create_directories(HostileRuntime);
        const fs::path Target = Root / "target.instance.json";
        {
            FJsonValue::Object Meta;
            Meta.emplace("name", FJsonValue("evil"));
            Meta.emplace("pid", FJsonValue(static_cast<std::int64_t>(::getpid())));
            Meta.emplace("schemaVersion", FJsonValue(std::int64_t{1}));
            Meta.emplace("socket", FJsonValue((Root / "evil.sock").string()));
            std::ofstream(Target) << FJsonValue(std::move(Meta)).Serialize();
        }
        fs::create_symlink(Target, HostileRuntime / "evil.instance.json");
        FLocalIpcResolveRequest Request;
        Request.RuntimeDirectory = HostileRuntime;
        Request.InstanceName = "evil";
        auto Linked = ResolveInstanceSocket(Request);
        Expect(!Linked.has_value(), "symlinked metadata is rejected");

        Expect(::mkfifo((HostileRuntime / "fifo.instance.json").c_str(), 0600) == 0,
               "FIFO metadata is created");
        Request.InstanceName = "fifo";
        const auto Began = std::chrono::steady_clock::now();
        auto Blocked = ResolveInstanceSocket(Request);
        const auto Elapsed = std::chrono::steady_clock::now() - Began;
        Expect(!Blocked.has_value(), "FIFO metadata is rejected");
        Expect(Elapsed < std::chrono::seconds(1), "FIFO metadata does not block resolution");

        {
            FJsonValue::Object Meta;
            Meta.emplace("name", FJsonValue("reused"));
            Meta.emplace("pid", FJsonValue(static_cast<std::int64_t>(::getpid())));
            Meta.emplace("schemaVersion", FJsonValue(std::int64_t{1}));
            Meta.emplace("socket", FJsonValue((Root / "reused.sock").string()));
            Meta.emplace("startTime", FJsonValue(std::int64_t{1}));
            std::ofstream(HostileRuntime / "reused.instance.json")
                << FJsonValue(std::move(Meta)).Serialize();
        }
        Request.InstanceName = "reused";
        auto Reused = ResolveInstanceSocket(Request);
        Expect(!Reused.has_value(), "metadata with a mismatched process start time is rejected");
        if (!Reused)
            ExpectError(Reused.error(), ELocalIpcError::NotFound, "mismatched startTime code");
    }

    {
        const fs::path ReplacedSocket = Root / "replaced.sock";
        FLocalIpcServerOptions Options;
        Options.InstanceName = "replaced";
        Options.RuntimeDirectory = Runtime;
        Options.SocketPath = ReplacedSocket.string();
        Options.Handler = [](std::string_view Message) { return ReplyTrue(Message); };
        auto Server = FLocalIpcServer::Start(std::move(Options));
        Expect(Server.has_value(), "inode guard server starts");
        if (Server)
        {
            Expect(::unlink(ReplacedSocket.c_str()) == 0, "socket is unlinked for replacement");
            Expect(MakeZombieSocket(ReplacedSocket.string()), "replacement socket is created");
            Server->Stop();
            struct stat Replaced{};
            Expect(::lstat(ReplacedSocket.c_str(), &Replaced) == 0 && S_ISSOCK(Replaced.st_mode),
                   "Stop leaves a socket it did not create");
            ::unlink(ReplacedSocket.c_str());
        }
    }

    return Failures == 0 ? 0 : 1;
}
