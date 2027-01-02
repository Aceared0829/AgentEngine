#include <AgentEngine/CLI/Registry.h>
#include <AgentEngine/IPC/LocalIpc.h>
#include <AgentEngine/IPC/RemoteCli.h>
#include <AgentEngine/Protocol/CommandRpc.h>
#include <AgentEngine/Protocol/McpServer.h>

#include "Commands/Assets.h"
#include "Commands/Members.h"

#if !defined(AGENT_LOCAL_IPC_SUPPORTED)
#if defined(__linux__)
#define AGENT_LOCAL_IPC_SUPPORTED 1
#else
#define AGENT_LOCAL_IPC_SUPPORTED 0
#endif
#endif

#if AGENT_LOCAL_IPC_SUPPORTED
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace
{
#if AGENT_LOCAL_IPC_SUPPORTED
    volatile sig_atomic_t StopRequested = 0;

    void HandleStop(int)
    {
        StopRequested = 1;
    }
#endif

    struct FCliInvocation
    {
        bool bServe = false;
        bool bMcp = false;
        bool bRuntime = false;
        bool bJson = false;
        std::optional<std::string> ServePath;
        std::optional<std::string> Connect;
        std::optional<std::string> Instance;
        std::optional<std::string> RuntimeDirectory;
        std::vector<std::string_view> Rest;
        std::string UsageError;
    };

    int Usage(std::string_view Message)
    {
        std::cerr << Message << '\n';
        return 2;
    }

    [[nodiscard]] bool TakeValue(const std::vector<std::string_view>& Arguments, std::size_t& Index,
                                 std::optional<std::string>& Target, std::string_view Flag, std::string& Error)
    {
        if (Target.has_value())
        {
            Error = "Duplicate option " + std::string(Flag);
            return false;
        }
        if (Index + 1 >= Arguments.size() || Arguments[Index + 1].starts_with("--"))
        {
            Error = "Missing value for " + std::string(Flag);
            return false;
        }
        if (Arguments[Index + 1].empty())
        {
            Error = "Empty value for " + std::string(Flag);
            return false;
        }
        Target = std::string(Arguments[Index + 1]);
        Index += 2;
        return true;
    }

    [[nodiscard]] FCliInvocation ParseInvocation(const std::vector<std::string_view>& Arguments)
    {
        FCliInvocation Mode;
        std::size_t Index = 0;
        while (Index < Arguments.size())
        {
            const std::string_view Token = Arguments[Index];
            if (Token == "--mcp")
            {
                if (Mode.bMcp)
                {
                    Mode.UsageError = "Duplicate option --mcp";
                    return Mode;
                }
                Mode.bMcp = true;
                ++Index;
                continue;
            }
            if (Token == "--serve")
            {
                if (Mode.bServe)
                {
                    Mode.UsageError = "Duplicate option --serve";
                    return Mode;
                }
                Mode.bServe = true;
                if (!TakeValue(Arguments, Index, Mode.ServePath, "--serve", Mode.UsageError))
                    return Mode;
                continue;
            }
            if (Token == "--connect")
            {
                if (!TakeValue(Arguments, Index, Mode.Connect, "--connect", Mode.UsageError))
                    return Mode;
                continue;
            }
            if (Token == "--instance")
            {
                if (!TakeValue(Arguments, Index, Mode.Instance, "--instance", Mode.UsageError))
                    return Mode;
                continue;
            }
            if (Token == "--runtime-directory")
            {
                Mode.bRuntime = true;
                if (!TakeValue(Arguments, Index, Mode.RuntimeDirectory, "--runtime-directory", Mode.UsageError))
                    return Mode;
                continue;
            }
            if (Token == "--json" && Index == 0)
            {
                Mode.bJson = true;
                ++Index;
                continue;
            }
            break;
        }
        Mode.Rest.assign(Arguments.begin() + static_cast<std::ptrdiff_t>(Index), Arguments.end());
        if (Mode.bJson)
            Mode.Rest.insert(Mode.Rest.begin(), "--json");
        return Mode;
    }

#if AGENT_LOCAL_IPC_SUPPORTED
    [[nodiscard]] std::int64_t CurrentProcessId()
    {
        return static_cast<std::int64_t>(::getpid());
    }

    void WaitUntilStop()
    {
        bool bWatchStdin = false;
        struct stat Status{};
        if (::fstat(STDIN_FILENO, &Status) == 0)
            bWatchStdin = S_ISFIFO(Status.st_mode) || S_ISSOCK(Status.st_mode);
        while (StopRequested == 0)
        {
            if (!bWatchStdin)
            {
                ::poll(nullptr, 0, 200);
                continue;
            }
            pollfd Descriptor{};
            Descriptor.fd = STDIN_FILENO;
            Descriptor.events = POLLIN;
            const int Ready = ::poll(&Descriptor, 1, 200);
            if (StopRequested != 0)
                break;
            if (Ready < 0)
            {
                if (errno == EINTR)
                    continue;
                break;
            }
            if (Ready == 0)
                continue;
            if ((Descriptor.revents & (POLLERR | POLLNVAL)) != 0)
                break;
            if ((Descriptor.revents & (POLLIN | POLLHUP)) == 0)
                continue;
            char Buffer[256];
            const ssize_t Count = ::read(STDIN_FILENO, Buffer, sizeof(Buffer));
            if (Count == 0 || (Count < 0 && errno != EINTR && errno != EAGAIN))
                break;
        }
    }
#endif

    [[nodiscard]] std::optional<std::filesystem::path> AbsolutePath(const std::optional<std::string>& Text,
                                                                    std::string& Error)
    {
        if (!Text)
            return std::nullopt;
        try
        {
            return std::filesystem::absolute(*Text);
        }
        catch (const std::filesystem::filesystem_error& Failure)
        {
            Error = Failure.what();
            return std::nullopt;
        }
    }

#if !AGENT_LOCAL_IPC_SUPPORTED
    int Serve(const AgentEngine::CommandRegistry&, const AgentEngine::CommandContext&,
              const AgentEngine::TypeRegistry&, const FCliInvocation& Mode)
    {
        if (Mode.bMcp || Mode.Connect || !Mode.Rest.empty())
            return Usage("--serve cannot be combined with --connect, --mcp, or a command");
        std::cerr << "Local IPC server is not implemented on this platform\n";
        return 1;
    }
#else
    int Serve(const AgentEngine::CommandRegistry& Registry, const AgentEngine::CommandContext& Context,
              const AgentEngine::TypeRegistry& Types, const FCliInvocation& Mode)
    {
        if (Mode.bMcp || Mode.Connect || !Mode.Rest.empty())
            return Usage("--serve cannot be combined with --connect, --mcp, or a command");
        std::string PathError;
        const std::optional<std::filesystem::path> Socket = AbsolutePath(Mode.ServePath, PathError);
        if (!PathError.empty() || !Socket)
            return Usage(PathError.empty() ? "Missing value for --serve" : PathError);
        std::optional<std::filesystem::path> Runtime = AbsolutePath(Mode.RuntimeDirectory, PathError);
        if (!PathError.empty())
            return Usage(PathError);

        AgentEngine::FJsonRpcRouter Router;
        AgentEngine::RegisterCommandRpc(Router, Registry, Context, &Types);
        AgentEngine::FLocalIpcServerOptions Options;
        Options.InstanceName = Mode.Instance ? *Mode.Instance : "pid-" + std::to_string(CurrentProcessId());
        Options.SocketPath = Socket->string();
        if (Runtime)
            Options.RuntimeDirectory = std::move(*Runtime);
        Options.Handler = [&Router](std::string_view Message) { return Router.Dispatch(Message); };
        struct sigaction Action{};
        Action.sa_handler = HandleStop;
        sigemptyset(&Action.sa_mask);
        Action.sa_flags = 0;
        sigaction(SIGINT, &Action, nullptr);
        sigaction(SIGTERM, &Action, nullptr);
        sigaction(SIGHUP, &Action, nullptr);
        ::signal(SIGPIPE, SIG_IGN);
        auto Server = AgentEngine::FLocalIpcServer::Start(std::move(Options));
        if (!Server)
        {
            std::cerr << Server.error().Message << '\n';
            return 1;
        }
        WaitUntilStop();
        Server->Stop();
        return 0;
    }
#endif

    [[nodiscard]] AgentEngine::FLocalIpcResolveRequest ResolveRequest(const FCliInvocation& Mode, const char* Endpoint,
                                                                     std::string& Error)
    {
        AgentEngine::FLocalIpcResolveRequest Request;
        if (Mode.Connect)
        {
            if (auto Path = AbsolutePath(Mode.Connect, Error))
                Request.ConnectPath = Path->string();
        }
        if (!Error.empty())
            return Request;
        if (Endpoint != nullptr && Endpoint[0] != '\0')
            Request.Endpoint = std::string(Endpoint);
        if (Mode.Instance)
            Request.InstanceName = *Mode.Instance;
        if (Mode.RuntimeDirectory)
        {
            if (auto Runtime = AbsolutePath(Mode.RuntimeDirectory, Error))
                Request.RuntimeDirectory = std::move(*Runtime);
        }
        return Request;
    }

    [[nodiscard]] bool WantsRemote(const FCliInvocation& Mode, const char* Endpoint)
    {
        return Mode.Connect.has_value() || Mode.Instance.has_value() || Mode.bRuntime ||
               (Endpoint != nullptr && Endpoint[0] != '\0');
    }
}

AgentEngine::RegistrationResult RegisterAgentCLICommandsTypes(AgentEngine::TypeRegistry& Registry);
AgentEngine::RegistrationResult RegisterAgentCLICommandsCLI(AgentEngine::CommandRegistry& Registry);

int main(int argc, char** argv)
{
#if AGENT_LOCAL_IPC_SUPPORTED
    ::signal(SIGPIPE, SIG_IGN);
#endif
    const std::vector<std::string_view> Arguments(argv + 1, argv + argc);
    const FCliInvocation Mode = ParseInvocation(Arguments);
    if (!Mode.UsageError.empty())
        return Usage(Mode.UsageError);

    AgentEngine::TypeRegistry Types;
    if (auto Result = RegisterAgentCLICommandsTypes(Types); !Result)
    {
        std::cerr << Result.error() << '\n';
        return 1;
    }
    AgentEngine::CommandRegistry Registry;
    Registry.SetTypeRegistry(&Types);
    if (auto Result = RegisterAgentCLICommandsCLI(Registry); !Result)
    {
        std::cerr << Result.error() << '\n';
        return 1;
    }

    Demo::AssetStore Store{{"Brick"}};
    Demo::MemberStore Members;
    AgentEngine::CommandContext Context;
    Context.Bind(Store);
    Context.Bind(Members);

    const char* Endpoint = std::getenv("AGENT_ENGINE_ENDPOINT");
    if (Mode.bServe)
        return Serve(Registry, Context, Types, Mode);
    if (Mode.bMcp)
    {
        if (!Mode.Rest.empty())
            return Usage("--mcp does not accept a command");
        if (WantsRemote(Mode, Endpoint))
        {
            if (Mode.bRuntime && !Mode.RuntimeDirectory)
                return Usage("Missing value for --runtime-directory");
            std::string PathError;
            const auto Request = ResolveRequest(Mode, Endpoint, PathError);
            if (!PathError.empty())
                return Usage(PathError);
            auto Client = AgentEngine::ConnectRemoteCli(Request);
            if (!Client)
                return AgentEngine::ReportHostFailure(Client.error(), false, std::cout, std::cerr);
            AgentEngine::FRemoteCommandBackend Backend(*Client);
            return AgentEngine::RunMcpStdio(std::cin, std::cout, Backend);
        }
        return AgentEngine::RunMcpStdio(std::cin, std::cout, Registry, &Context, &Types);
    }
    if (WantsRemote(Mode, Endpoint))
    {
        if (Mode.bRuntime && !Mode.RuntimeDirectory)
            return Usage("Missing value for --runtime-directory");
        std::string PathError;
        const auto Request = ResolveRequest(Mode, Endpoint, PathError);
        if (!PathError.empty())
            return Usage(PathError);
        return AgentEngine::RunResolvedRemoteCli(Request, Mode.Rest, std::cout, std::cerr);
    }
    return Registry.Run(Mode.Rest, Context);
}
