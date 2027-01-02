#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef AGENT_CLI_PATH
#error AGENT_CLI_PATH must point at the AgentCLI executable
#endif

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

    struct FOutput
    {
        int Exit = -1;
        std::string Out;
        std::string Err;
    };

    struct FFd
    {
        int Value = -1;
        ~FFd()
        {
            if (Value >= 0)
                ::close(Value);
        }
        FFd() = default;
        explicit FFd(int InValue) : Value(InValue) {}
        FFd(const FFd&) = delete;
        FFd& operator=(const FFd&) = delete;
        FFd(FFd&& Other) noexcept : Value(Other.Value) { Other.Value = -1; }
        FFd& operator=(FFd&& Other) noexcept
        {
            if (this != &Other)
            {
                if (Value >= 0)
                    ::close(Value);
                Value = Other.Value;
                Other.Value = -1;
            }
            return *this;
        }
        int Release()
        {
            const int Saved = Value;
            Value = -1;
            return Saved;
        }
    };

    [[nodiscard]] bool WriteAll(int Fd, std::string_view Bytes)
    {
        while (!Bytes.empty())
        {
            const ssize_t Written = ::write(Fd, Bytes.data(), Bytes.size());
            if (Written < 0)
            {
                if (errno == EINTR)
                    continue;
                return false;
            }
            Bytes.remove_prefix(static_cast<std::size_t>(Written));
        }
        return true;
    }

    void ReadReady(int Fd, std::string& Out)
    {
        char Buffer[4096];
        while (true)
        {
            const ssize_t Count = ::read(Fd, Buffer, sizeof(Buffer));
            if (Count > 0)
            {
                Out.append(Buffer, static_cast<std::size_t>(Count));
                continue;
            }
            if (Count < 0 && (errno == EINTR))
                continue;
            break;
        }
    }

    FOutput Execute(const std::vector<std::string>& Args, std::string_view Input, int TimeoutMs)
    {
        int InputPipe[2] = {-1, -1};
        int OutputPipe[2] = {-1, -1};
        int ErrorPipe[2] = {-1, -1};
        FOutput Result;
        if (::pipe2(InputPipe, O_CLOEXEC) != 0 || ::pipe2(OutputPipe, O_CLOEXEC) != 0 ||
            ::pipe2(ErrorPipe, O_CLOEXEC) != 0)
        {
            Result.Err = "pipe failed";
            return Result;
        }
        FFd InputRead(InputPipe[0]);
        FFd InputWrite(InputPipe[1]);
        FFd OutputRead(OutputPipe[0]);
        FFd OutputWrite(OutputPipe[1]);
        FFd ErrorRead(ErrorPipe[0]);
        FFd ErrorWrite(ErrorPipe[1]);
        const pid_t Pid = ::fork();
        if (Pid < 0)
        {
            Result.Err = "fork failed";
            return Result;
        }
        if (Pid == 0)
        {
            ::dup2(InputRead.Value, STDIN_FILENO);
            ::dup2(OutputWrite.Value, STDOUT_FILENO);
            ::dup2(ErrorWrite.Value, STDERR_FILENO);
            ::unsetenv("AGENT_ENGINE_ENDPOINT");
            std::vector<char*> Argv;
            Argv.reserve(Args.size() + 1);
            for (const std::string& Arg : Args)
                Argv.push_back(const_cast<char*>(Arg.c_str()));
            Argv.push_back(nullptr);
            ::execv(Argv[0], Argv.data());
            std::fprintf(stderr, "exec failed: %s\n", std::strerror(errno));
            _exit(127);
        }
        InputRead = FFd{};
        OutputWrite = FFd{};
        ErrorWrite = FFd{};
        if (!Input.empty())
            if (!WriteAll(InputWrite.Value, Input))
                Result.Err += "write failed";
        InputWrite = FFd{};
        ::fcntl(OutputRead.Value, F_SETFL, O_NONBLOCK);
        ::fcntl(ErrorRead.Value, F_SETFL, O_NONBLOCK);
        const auto Deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(TimeoutMs);
        while (true)
        {
            pollfd Polls[2]{};
            Polls[0].fd = OutputRead.Value;
            Polls[0].events = POLLIN;
            Polls[1].fd = ErrorRead.Value;
            Polls[1].events = POLLIN;
            const int Remaining = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                         Deadline - std::chrono::steady_clock::now())
                                                         .count());
            if (Remaining <= 0)
            {
                ::kill(Pid, SIGKILL);
                int Status = 0;
                ::waitpid(Pid, &Status, 0);
                Result.Exit = -1;
                Result.Err += "timeout";
                return Result;
            }
            ::poll(Polls, 2, Remaining > 50 ? 50 : Remaining);
            ReadReady(OutputRead.Value, Result.Out);
            ReadReady(ErrorRead.Value, Result.Err);
            int Status = 0;
            const pid_t Done = ::waitpid(Pid, &Status, WNOHANG);
            if (Done == Pid)
            {
                ReadReady(OutputRead.Value, Result.Out);
                ReadReady(ErrorRead.Value, Result.Err);
                if (WIFEXITED(Status))
                    Result.Exit = WEXITSTATUS(Status);
                else if (WIFSIGNALED(Status))
                    Result.Exit = 128 + WTERMSIG(Status);
                return Result;
            }
        }
    }

    struct FServe
    {
        pid_t Pid = -1;
        int Stdin = -1;
        std::filesystem::path Log;

        FServe() = default;
        FServe(const FServe&) = delete;
        FServe& operator=(const FServe&) = delete;
        FServe(FServe&& Other) noexcept
            : Pid(Other.Pid)
            , Stdin(Other.Stdin)
            , Log(std::move(Other.Log))
        {
            Other.Pid = -1;
            Other.Stdin = -1;
        }
        FServe& operator=(FServe&& Other) noexcept
        {
            if (this != &Other)
            {
                Stop();
                Pid = Other.Pid;
                Stdin = Other.Stdin;
                Log = std::move(Other.Log);
                Other.Pid = -1;
                Other.Stdin = -1;
            }
            return *this;
        }

        ~FServe() { Stop(); }

        int Stop()
        {
            if (Pid <= 0)
                return 0;
            if (Stdin >= 0)
            {
                ::close(Stdin);
                Stdin = -1;
            }
            const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            int Status = 0;
            while (std::chrono::steady_clock::now() < Deadline)
            {
                const pid_t Done = ::waitpid(Pid, &Status, WNOHANG);
                if (Done == Pid)
                {
                    Pid = -1;
                    return WIFEXITED(Status) ? WEXITSTATUS(Status) : 128 + WTERMSIG(Status);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            ::kill(Pid, SIGTERM);
            const auto TermDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
            while (std::chrono::steady_clock::now() < TermDeadline)
            {
                const pid_t Done = ::waitpid(Pid, &Status, WNOHANG);
                if (Done == Pid)
                {
                    Pid = -1;
                    return WIFEXITED(Status) ? WEXITSTATUS(Status) : 128 + WTERMSIG(Status);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            ::kill(Pid, SIGKILL);
            ::waitpid(Pid, &Status, 0);
            Pid = -1;
            return WIFEXITED(Status) ? WEXITSTATUS(Status) : 128 + WTERMSIG(Status);
        }
    };

    FServe StartServe(const std::filesystem::path& Socket, const std::filesystem::path& Runtime, const std::filesystem::path& Log)
    {
        int InputPipe[2] = {-1, -1};
        FServe Serve;
        Serve.Log = Log;
        if (::pipe2(InputPipe, O_CLOEXEC) != 0)
            return Serve;
        const int LogFd = ::open(Log.c_str(), O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0644);
        const pid_t Pid = ::fork();
        if (Pid < 0)
        {
            ::close(InputPipe[0]);
            ::close(InputPipe[1]);
            if (LogFd >= 0)
                ::close(LogFd);
            return Serve;
        }
        if (Pid == 0)
        {
            ::dup2(InputPipe[0], STDIN_FILENO);
            if (LogFd >= 0)
            {
                ::dup2(LogFd, STDOUT_FILENO);
                ::dup2(LogFd, STDERR_FILENO);
            }
            ::unsetenv("AGENT_ENGINE_ENDPOINT");
            const std::string Cli = AGENT_CLI_PATH;
            const std::string SocketText = Socket.string();
            const std::string RuntimeText = Runtime.string();
            char* Argv[] = {const_cast<char*>(Cli.c_str()), const_cast<char*>("--serve"),
                            const_cast<char*>(SocketText.c_str()), const_cast<char*>("--runtime-directory"),
                            const_cast<char*>(RuntimeText.c_str()), nullptr};
            ::execv(Argv[0], Argv);
            std::fprintf(stderr, "serve exec failed\n");
            _exit(127);
        }
        ::close(InputPipe[0]);
        if (LogFd >= 0)
            ::close(LogFd);
        Serve.Pid = Pid;
        Serve.Stdin = InputPipe[1];
        return Serve;
    }

    void DumpLog(const std::filesystem::path& Log)
    {
        std::ifstream In(Log);
        std::stringstream Buffer;
        Buffer << In.rdbuf();
        const std::string Text = Buffer.str();
        if (!Text.empty())
            std::fprintf(stderr, "server log %s:\n%s\n", Log.c_str(), Text.c_str());
    }

    std::vector<std::string> WithCli(const std::vector<std::string>& Args)
    {
        std::vector<std::string> Result{AGENT_CLI_PATH};
        Result.insert(Result.end(), Args.begin(), Args.end());
        return Result;
    }

    FOutput RunCli(const std::vector<std::string>& Args, std::string_view Input = {}, int TimeoutMs = 8000)
    {
        return Execute(WithCli(Args), Input, TimeoutMs);
    }

    bool WaitReady(const std::filesystem::path& Socket, const std::filesystem::path& Runtime)
    {
        for (int Attempt = 0; Attempt < 100; ++Attempt)
        {
            const FOutput Result = RunCli({"--connect", Socket.string(), "--runtime-directory", Runtime.string(), "counter", "get"},
                                          {}, 2000);
            if (Result.Exit == 0)
                return true;
            if (Result.Exit != 1)
            {
                std::fprintf(stderr, "ready failed exit %d stdout [%s] stderr [%s]\n", Result.Exit, Result.Out.c_str(),
                             Result.Err.c_str());
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        return false;
    }

    void Compare(const std::filesystem::path& Socket, const std::filesystem::path& Runtime, const std::vector<std::string>& Args,
                 const char* Message)
    {
        const FOutput Local = RunCli(Args);
        std::vector<std::string> RemoteArgs{"--connect", Socket.string(), "--runtime-directory", Runtime.string()};
        RemoteArgs.insert(RemoteArgs.end(), Args.begin(), Args.end());
        const FOutput Remote = RunCli(RemoteArgs);
        if (Local.Exit != Remote.Exit || Local.Out != Remote.Out || Local.Err != Remote.Err)
        {
            ++Failures;
            std::fprintf(stderr, "FAIL: %s\n local %d [%s] [%s]\n remote %d [%s] [%s]\n", Message, Local.Exit,
                         Local.Out.c_str(), Local.Err.c_str(), Remote.Exit, Remote.Out.c_str(), Remote.Err.c_str());
        }
    }

    std::string Frame(std::string_view Body)
    {
        return "Content-Length: " + std::to_string(Body.size()) + "\r\n\r\n" + std::string(Body);
    }

    std::vector<std::string> Decode(std::string_view Bytes)
    {
        std::vector<std::string> Frames;
        std::size_t Cursor = 0;
        while (Cursor < Bytes.size())
        {
            const std::size_t Header = Bytes.find("\r\n\r\n", Cursor);
            if (Header == std::string_view::npos)
                break;
            const std::string_view Head = Bytes.substr(Cursor, Header - Cursor);
            const std::string Prefix = "Content-Length: ";
            if (!Head.starts_with(Prefix))
                break;
            const int Length = std::stoi(std::string(Head.substr(Prefix.size())));
            const std::size_t Start = Header + 4;
            if (Start + static_cast<std::size_t>(Length) > Bytes.size())
                break;
            Frames.emplace_back(Bytes.substr(Start, static_cast<std::size_t>(Length)));
            Cursor = Start + static_cast<std::size_t>(Length);
        }
        return Frames;
    }
}

int main()
{
    namespace fs = std::filesystem;
    if (!fs::exists(AGENT_CLI_PATH))
    {
        std::fprintf(stderr, "FAIL: AgentCLI is missing at %s\n", AGENT_CLI_PATH);
        return 1;
    }
    std::string Pattern = (fs::temp_directory_path() / "agentengine-mcp-XXXXXX").string();
    std::vector<char> Name(Pattern.begin(), Pattern.end());
    Name.push_back('\0');
    if (::mkdtemp(Name.data()) == nullptr)
    {
        std::fprintf(stderr, "FAIL: mkdtemp\n");
        return 1;
    }
    const fs::path Root = Name.data();
    const fs::path Runtime = Root / "runtime";
    const fs::path SocketA = Root / "a.sock";
    const fs::path SocketB = Root / "b.sock";
    fs::create_directories(Runtime);
    FServe First = StartServe(SocketA, Runtime, Root / "a.log");
    Expect(First.Pid > 0, "first serve starts");
    Expect(WaitReady(SocketA, Runtime), "first serve accepts counter get");
    if (Failures != 0)
        DumpLog(First.Log);

    {
        const FOutput FirstIncrement = RunCli({"--connect", SocketA.string(), "counter", "increment", "--delta", "2"});
        Expect(FirstIncrement.Exit == 0 && FirstIncrement.Out == "2\n", "remote increment stores 2");
        const FOutput SecondIncrement = RunCli({"--connect", SocketA.string(), "counter", "increment", "--delta", "3"});
        Expect(SecondIncrement.Exit == 0 && SecondIncrement.Out == "5\n", "remote increment stores 5");
        const FOutput RemoteGet = RunCli({"--connect", SocketA.string(), "counter", "get"});
        Expect(RemoteGet.Exit == 0 && RemoteGet.Out == "5\n", "remote get keeps process state");
        const FOutput LocalGet = RunCli({"counter", "get"});
        Expect(LocalGet.Exit == 0 && LocalGet.Out == "0\n", "local counter is a different process");
        const FOutput JsonGet = RunCli({"--connect", SocketA.string(), "--json", "counter", "get"});
        Expect(JsonGet.Exit == 0 && JsonGet.Out.find("\"result\":5") != std::string::npos, "remote json result");
        const FOutput JsonFirst = RunCli({"--json", "--connect", SocketA.string(), "counter", "get"});
        Expect(JsonFirst.Exit == 0 && JsonFirst.Out.find("\"result\":5") != std::string::npos,
               "--json before --connect keeps remote json semantics");

        constexpr std::size_t EscapedQuotes = 5u * 1024u * 1024u;
        std::string EncodedOverflow = R"({"Text":")";
        EncodedOverflow.reserve(EscapedQuotes * 2 + 32);
        for (std::size_t Index = 0; Index < EscapedQuotes; ++Index)
            EncodedOverflow += R"(\")";
        EncodedOverflow += R"(","Count":1})";
        const FOutput TooLargeFrame = RunCli(
            {"--connect", SocketA.string(), "--json", "test", "repeat", "--input-json", "-"},
            EncodedOverflow, 15000);
        Expect(TooLargeFrame.Exit == 4 &&
               TooLargeFrame.Out.find("INPUT_TOO_LARGE") != std::string::npos &&
               TooLargeFrame.Out.find("HOST_UNAVAILABLE") == std::string::npos,
               "encoded stdin frame limit is reported as input too large");

        const std::string RawOverflow(16u * 1024u * 1024u + 1, ' ');
        const FOutput TooLargeStdin = RunCli(
            {"--connect", SocketA.string(), "test", "repeat", "--input-json", "-"},
            RawOverflow, 15000);
        Expect(TooLargeStdin.Exit == 4 &&
               TooLargeStdin.Err.find("INPUT_TOO_LARGE") != std::string::npos &&
               TooLargeStdin.Err.find("HOST_UNAVAILABLE") == std::string::npos,
               "raw stdin limit is distinct from host failure");
    }

    Compare(SocketA, Runtime, {"--json", "test", "add", "--left", "2", "--right", "3"}, "exit 0 json parity");
    Compare(SocketA, Runtime, {"test", "add", "--left", "2", "--right", "3"}, "exit 0 text parity");
    Compare(SocketA, Runtime, {"test", "add", "--left", "1"}, "exit 2 parity");
    Compare(SocketA, Runtime, {"missing", "command"}, "exit 3 parity");
    Compare(SocketA, Runtime, {"test", "add", "--left", "nope", "--right", "1"}, "exit 4 parity");
    Compare(SocketA, Runtime, {"test", "positive", "--value", "-1"}, "exit 5 parity");
    Compare(SocketA, Runtime, {"commands", "list", "--category", "counter"}, "counter list parity");

    FServe Second = StartServe(SocketB, Runtime, Root / "b.log");
    Expect(Second.Pid > 0, "second serve starts");
    Expect(WaitReady(SocketB, Runtime), "second serve accepts counter get");
    {
        const FOutput Ambiguous = RunCli({"--runtime-directory", Runtime.string(), "--json", "counter", "get"});
        Expect(Ambiguous.Exit == 1, "two unnamed instances do not guess");
        Expect(Ambiguous.Out.find("AMBIGUOUS_INSTANCE") != std::string::npos, "ambiguous error code");
    }
    const int SecondExit = Second.Stop();
    Expect(SecondExit == 0, "second serve stops on stdin EOF");

    {
        const std::string Input = Frame(R"({"id":1,"jsonrpc":"2.0","method":"initialize","params":{"capabilities":{},"clientInfo":{"name":"test","version":"0"},"protocolVersion":"2024-11-05"}})") +
                                  Frame(R"({"jsonrpc":"2.0","method":"notifications/initialized"})") +
                                  Frame(R"({"id":2,"jsonrpc":"2.0","method":"tools/call","params":{"arguments":{},"name":"counter_get"}})");
        const FOutput Mcp = RunCli({"--mcp", "--connect", SocketA.string(), "--runtime-directory", Runtime.string()}, Input, 8000);
        Expect(Mcp.Exit == 0, "mcp connect exits 0");
        const std::vector<std::string> Frames = Decode(Mcp.Out);
        Expect(Frames.size() == 2, "mcp returns initialize and tools/call");
        if (Frames.size() == 2)
        {
            Expect(Frames[0].find("\"protocolVersion\":\"2024-11-05\"") != std::string::npos, "mcp initialize");
            Expect(Frames[0].find("\"name\":\"AgentEngine\"") != std::string::npos, "mcp server name");
            Expect(Frames[1].find("\"isError\":false") != std::string::npos, "mcp tool success");
            Expect(Frames[1].find("\"text\":\"5\"") != std::string::npos, "mcp reads the hosted counter");
        }
        else
        {
            std::fprintf(stderr, "mcp stdout [%s]\n mcp stderr [%s]\n", Mcp.Out.c_str(), Mcp.Err.c_str());
        }
    }

    const FOutput Missing = RunCli({"--connect", (Root / "missing.sock").string(), "--json", "counter", "get"});
    Expect(Missing.Exit == 1 && Missing.Out.find("HOST_UNAVAILABLE") != std::string::npos, "missing host is exit 1");

    const int FirstExit = First.Stop();
    Expect(FirstExit == 0, "first serve stops on stdin EOF");
    if (Failures != 0)
    {
        DumpLog(Root / "a.log");
        DumpLog(Root / "b.log");
    }
    std::error_code RemoveError;
    fs::remove_all(Root, RemoveError);
    return Failures == 0 ? 0 : 1;
}
