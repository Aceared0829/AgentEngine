#include <AgentEngine/IPC/LocalIpc.h>

#include <AgentEngine/Protocol/Framing.h>

#include <atomic>
#include <charconv>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <deque>
#include <limits>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#if !defined(AGENT_LOCAL_IPC_SUPPORTED)
#if defined(__linux__)
#define AGENT_LOCAL_IPC_SUPPORTED 1
#else
#define AGENT_LOCAL_IPC_SUPPORTED 0
#endif
#endif

#if !AGENT_LOCAL_IPC_SUPPORTED

namespace AgentEngine
{
    namespace
    {
        [[nodiscard]] FLocalIpcError NotImplemented()
        {
            return {ELocalIpcError::Unavailable, "local IPC is not implemented on this platform"};
        }

        const std::string& EmptyString()
        {
            static const std::string Value;
            return Value;
        }

        const std::filesystem::path& EmptyPath()
        {
            static const std::filesystem::path Value;
            return Value;
        }
    }

    struct FLocalIpcServer::FImpl
    {
    };

    struct FLocalIpcClient::FImpl
    {
    };

    FLocalIpcServer::FLocalIpcServer(std::unique_ptr<FImpl> InImpl) noexcept
        : Impl(std::move(InImpl))
    {
    }

    FLocalIpcServer::FLocalIpcServer(FLocalIpcServer&&) noexcept = default;
    FLocalIpcServer& FLocalIpcServer::operator=(FLocalIpcServer&&) noexcept = default;
    FLocalIpcServer::~FLocalIpcServer() = default;

    void FLocalIpcServer::Stop() noexcept {}

    const std::string& FLocalIpcServer::SocketPath() const noexcept { return EmptyString(); }
    const std::string& FLocalIpcServer::InstanceName() const noexcept { return EmptyString(); }
    const std::filesystem::path& FLocalIpcServer::MetadataPath() const noexcept { return EmptyPath(); }

    std::expected<FLocalIpcServer, FLocalIpcError> FLocalIpcServer::Start(FLocalIpcServerOptions)
    {
        return std::unexpected(NotImplemented());
    }

    FLocalIpcClient::FLocalIpcClient(std::unique_ptr<FImpl> InImpl) noexcept
        : Impl(std::move(InImpl))
    {
    }

    FLocalIpcClient::FLocalIpcClient(FLocalIpcClient&&) noexcept = default;
    FLocalIpcClient& FLocalIpcClient::operator=(FLocalIpcClient&&) noexcept = default;
    FLocalIpcClient::~FLocalIpcClient() = default;

    std::expected<FLocalIpcClient, FLocalIpcError> FLocalIpcClient::Connect(
        std::string, std::chrono::milliseconds)
    {
        return std::unexpected(NotImplemented());
    }

    std::expected<FJsonValue, FLocalIpcError> FLocalIpcClient::Call(
        std::string_view, const FJsonValue*, std::optional<std::chrono::milliseconds>)
    {
        return std::unexpected(NotImplemented());
    }

    void FLocalIpcClient::Close() noexcept {}

    std::expected<std::string, FLocalIpcError> ResolveInstanceSocket(const FLocalIpcResolveRequest&)
    {
        return std::unexpected(NotImplemented());
    }
}

#else

#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace AgentEngine
{
    namespace
    {
        constexpr std::string_view InternalErrorBody =
            R"({"error":{"code":-32603,"message":"Internal error"},"id":null,"jsonrpc":"2.0"})";
        constexpr std::chrono::milliseconds ProbeTimeout{200};
        constexpr std::size_t MaxMetadataBytes = 65536;
        constexpr std::size_t MaxConcurrentConnections = 64;
        constexpr std::chrono::milliseconds AcceptBackoff{10};

        std::atomic<std::int64_t> NextRequestId{1};
        std::atomic<std::uint64_t> NextTempId{1};

        class FUniqueFd
        {
        public:
            FUniqueFd() = default;
            explicit FUniqueFd(int InFd) noexcept : Value(InFd) {}
            ~FUniqueFd() { Reset(); }

            FUniqueFd(const FUniqueFd&) = delete;
            FUniqueFd& operator=(const FUniqueFd&) = delete;

            FUniqueFd(FUniqueFd&& Other) noexcept : Value(Other.Release()) {}
            FUniqueFd& operator=(FUniqueFd&& Other) noexcept
            {
                if (this != &Other)
                    Reset(Other.Release());
                return *this;
            }

            void Reset(int InFd = -1) noexcept
            {
                if (Value >= 0)
                    ::close(Value);
                Value = InFd;
            }

            [[nodiscard]] int Get() const noexcept { return Value; }
            [[nodiscard]] int Release() noexcept
            {
                const int Fd = Value;
                Value = -1;
                return Fd;
            }
            [[nodiscard]] explicit operator bool() const noexcept { return Value >= 0; }

        private:
            int Value = -1;
        };

        struct FConnection
        {
            int Fd = -1;
            bool bBusy = false;
            std::atomic<bool> bDone{false};
        };

        struct FInstanceRecord
        {
            std::string Name;
            std::string Socket;
            std::int64_t Pid = -1;
            std::uint64_t StartTime = 0;
        };

        enum class EWait
        {
            Ready,
            Timeout,
            Error,
        };

        struct FWait
        {
            EWait Status = EWait::Error;
            int SavedErrno = 0;
            short Events = 0;
        };

        [[nodiscard]] const std::string* NonEmpty(const std::optional<std::string>& Value) noexcept
        {
            if (!Value.has_value() || Value->empty())
                return nullptr;
            return &(*Value);
        }

        [[nodiscard]] FLocalIpcError MakeError(ELocalIpcError Code, std::string Message)
        {
            return {Code, std::move(Message)};
        }

        [[nodiscard]] std::string ErrnoText(int Saved)
        {
            return std::generic_category().message(Saved);
        }

        [[nodiscard]] FLocalIpcError FromErrno(ELocalIpcError Fallback, const char* Action, int Saved)
        {
            if (Saved == EACCES || Saved == EPERM)
                return MakeError(ELocalIpcError::Permission, std::string(Action) + ": " + ErrnoText(Saved));
            if (Saved == ENOENT)
                return MakeError(ELocalIpcError::NotFound, std::string(Action) + ": " + ErrnoText(Saved));
            if (Saved == EADDRINUSE)
                return MakeError(ELocalIpcError::EndpointAlreadyInUse, std::string(Action) + ": " + ErrnoText(Saved));
            if (Saved == ENAMETOOLONG)
                return MakeError(ELocalIpcError::PathTooLong, std::string(Action) + ": " + ErrnoText(Saved));
            if (Saved == ETIMEDOUT)
                return MakeError(ELocalIpcError::Timeout, std::string(Action) + ": " + ErrnoText(Saved));
            if (Saved == ECONNREFUSED || Saved == ECONNRESET || Saved == ENOTCONN)
                return MakeError(ELocalIpcError::Unavailable, std::string(Action) + ": " + ErrnoText(Saved));
            return MakeError(Fallback, std::string(Action) + ": " + ErrnoText(Saved));
        }

        [[nodiscard]] bool IsValidUtf8(std::string_view Text) noexcept
        {
            std::size_t Index = 0;
            while (Index < Text.size())
            {
                const unsigned char Byte = static_cast<unsigned char>(Text[Index]);
                if (Byte < 0x80)
                {
                    ++Index;
                    continue;
                }
                std::size_t Length = 0;
                std::uint32_t Codepoint = 0;
                if ((Byte & 0xe0) == 0xc0)
                {
                    Length = 2;
                    Codepoint = Byte & 0x1f;
                }
                else if ((Byte & 0xf0) == 0xe0)
                {
                    Length = 3;
                    Codepoint = Byte & 0x0f;
                }
                else if ((Byte & 0xf8) == 0xf0)
                {
                    Length = 4;
                    Codepoint = Byte & 0x07;
                }
                else
                    return false;
                if (Index + Length > Text.size())
                    return false;
                for (std::size_t Offset = 1; Offset < Length; ++Offset)
                {
                    const unsigned char Continuation = static_cast<unsigned char>(Text[Index + Offset]);
                    if ((Continuation & 0xc0) != 0x80)
                        return false;
                    Codepoint = (Codepoint << 6) | (Continuation & 0x3f);
                }
                const bool bOverlong = (Length == 2 && Codepoint < 0x80) ||
                    (Length == 3 && Codepoint < 0x800) || (Length == 4 && Codepoint < 0x10000);
                if (bOverlong || Codepoint > 0x10ffff || (Codepoint >= 0xd800 && Codepoint <= 0xdfff))
                    return false;
                Index += Length;
            }
            return true;
        }

        [[nodiscard]] bool IsSafeInstanceName(std::string_view Name) noexcept
        {
            if (Name.empty() || Name.size() > 200 || Name == "." || Name == "..")
                return false;
            for (const unsigned char Byte : Name)
            {
                if (Byte < 0x20 || Byte == 0x7f || Byte == '/' || Byte == '\\')
                    return false;
            }
            return IsValidUtf8(Name);
        }

        [[nodiscard]] bool JsonStringsAreValidUtf8(const FJsonValue& Value)
        {
            switch (Value.Type())
            {
                case FJsonValue::EType::String:
                    return IsValidUtf8(Value.AsString());
                case FJsonValue::EType::Array:
                    for (const FJsonValue& Item : Value.AsArray())
                    {
                        if (!JsonStringsAreValidUtf8(Item))
                            return false;
                    }
                    return true;
                case FJsonValue::EType::Object:
                    for (const auto& [Key, Item] : Value.AsObject())
                    {
                        if (!IsValidUtf8(Key) || !JsonStringsAreValidUtf8(Item))
                            return false;
                    }
                    return true;
                default:
                    return true;
            }
        }

        [[nodiscard]] bool FillAddress(sockaddr_un& Address, const std::string& Path, FLocalIpcError& Error)
        {
            std::memset(&Address, 0, sizeof(Address));
            Address.sun_family = AF_UNIX;
            if (Path.empty() || Path.find('\0') != std::string::npos)
            {
                Error = MakeError(ELocalIpcError::Protocol, "socket path is empty or contains NUL");
                return false;
            }
            if (Path.size() >= sizeof(Address.sun_path))
            {
                Error = MakeError(ELocalIpcError::PathTooLong, "socket path exceeds sockaddr_un::sun_path");
                return false;
            }
            std::memcpy(Address.sun_path, Path.data(), Path.size());
            return true;
        }

        [[nodiscard]] std::chrono::milliseconds RemainingUntil(std::chrono::steady_clock::time_point Deadline)
        {
            const auto Now = std::chrono::steady_clock::now();
            if (Now >= Deadline)
                return std::chrono::milliseconds::zero();
            return std::chrono::ceil<std::chrono::milliseconds>(Deadline - Now);
        }

        [[nodiscard]] FWait WaitFd(int Fd, short Events, std::chrono::milliseconds Timeout)
        {
            const auto Budget = Timeout.count() < 0 ? std::chrono::milliseconds::zero() : Timeout;
            const auto Deadline = std::chrono::steady_clock::now() + Budget;
            while (true)
            {
                if (std::chrono::steady_clock::now() >= Deadline)
                    return {EWait::Timeout, 0, 0};
                const auto Left = RemainingUntil(Deadline);
                const int Milliseconds = Left.count() > 60000 ? 60000 : static_cast<int>(Left.count());
                pollfd Pfd{};
                Pfd.fd = Fd;
                Pfd.events = Events;
                const int Ready = ::poll(&Pfd, 1, Milliseconds);
                if (Ready < 0)
                {
                    if (errno == EINTR)
                        continue;
                    return {EWait::Error, errno, 0};
                }
                if (Ready > 0)
                    return {EWait::Ready, 0, Pfd.revents};
                if (std::chrono::steady_clock::now() >= Deadline)
                    return {EWait::Timeout, 0, 0};
            }
        }

        [[nodiscard]] bool IsPidAlive(std::int64_t Pid) noexcept
        {
            if (Pid <= 0 || Pid > static_cast<std::int64_t>(std::numeric_limits<pid_t>::max()))
                return false;
            return ::kill(static_cast<pid_t>(Pid), 0) == 0;
        }

        [[nodiscard]] std::uint64_t ReadProcessStartTime(std::int64_t Pid) noexcept
        {
#if defined(__linux__)
            const std::string Path = "/proc/" + std::to_string(Pid) + "/stat";
            std::FILE* File = std::fopen(Path.c_str(), "re");
            if (File == nullptr)
                return 0;
            char Buffer[4096];
            const std::size_t Read = std::fread(Buffer, 1, sizeof(Buffer) - 1, File);
            std::fclose(File);
            Buffer[Read] = '\0';
            const char* const End = Buffer + Read;
            const char* Cursor = std::strrchr(Buffer, ')');
            if (Cursor == nullptr || Cursor + 2 >= End)
                return 0;
            ++Cursor;
            while (Cursor < End && *Cursor == ' ')
                ++Cursor;
            // After the comm field, token 0 is field 3 (state); field 22 is starttime at index 19.
            for (int Token = 0; Token < 19 && Cursor < End; ++Token)
            {
                while (Cursor < End && *Cursor != ' ')
                    ++Cursor;
                while (Cursor < End && *Cursor == ' ')
                    ++Cursor;
            }
            if (Cursor >= End)
                return 0;
            std::uint64_t Value = 0;
            const auto [Pointer, Code] = std::from_chars(Cursor, End, Value);
            if (Code != std::errc{} || Pointer == Cursor)
                return 0;
            return Value;
#else
            (void)Pid;
            return 0;
#endif
        }

        [[nodiscard]] bool IsInstanceAlive(const FInstanceRecord& Record) noexcept
        {
            if (!IsPidAlive(Record.Pid))
                return false;
            if (Record.StartTime != 0)
            {
                const std::uint64_t Current = ReadProcessStartTime(Record.Pid);
                if (Current != 0 && Current != Record.StartTime)
                    return false;
            }
            return true;
        }

        [[nodiscard]] std::filesystem::path DefaultRuntimeDirectory()
        {
            if (const char* Xdg = std::getenv("XDG_RUNTIME_DIR"); Xdg != nullptr && Xdg[0] != '\0')
                return std::filesystem::path(Xdg) / "agentengine";
            return std::filesystem::path("/tmp") / ("agentengine-" + std::to_string(::getuid()));
        }

        [[nodiscard]] std::filesystem::path ResolveRuntimeDirectory(const std::optional<std::filesystem::path>& Override)
        {
            if (Override.has_value() && !Override->empty())
                return *Override;
            return DefaultRuntimeDirectory();
        }

        [[nodiscard]] std::expected<void, FLocalIpcError> EnsureRuntimeDirectory(const std::filesystem::path& Directory)
        {
            std::error_code Error;
            const std::filesystem::path Parent = Directory.parent_path();
            if (!Parent.empty())
                std::filesystem::create_directories(Parent, Error);
            if (::mkdir(Directory.c_str(), 0700) != 0 && errno != EEXIST)
                return std::unexpected(FromErrno(ELocalIpcError::Io, "mkdir runtime directory", errno));

            FUniqueFd Fd(::open(Directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
            if (!Fd)
                return std::unexpected(FromErrno(ELocalIpcError::Permission, "open runtime directory", errno));
            struct stat Status{};
            if (::fstat(Fd.Get(), &Status) != 0)
                return std::unexpected(FromErrno(ELocalIpcError::Io, "stat runtime directory", errno));
            if (!S_ISDIR(Status.st_mode))
                return std::unexpected(MakeError(ELocalIpcError::Io, "runtime path is not a directory"));
            if (Status.st_uid != ::geteuid())
                return std::unexpected(MakeError(ELocalIpcError::Permission, "runtime directory is owned by another user"));
            if ((Status.st_mode & 0077) != 0)
            {
                if (::fchmod(Fd.Get(), 0700) != 0)
                    return std::unexpected(FromErrno(ELocalIpcError::Permission, "chmod runtime directory", errno));
                if (::fstat(Fd.Get(), &Status) != 0)
                    return std::unexpected(FromErrno(ELocalIpcError::Io, "stat runtime directory", errno));
                if ((Status.st_mode & 0077) != 0)
                {
                    return std::unexpected(MakeError(ELocalIpcError::Permission, "runtime directory is not private"));
                }
            }
            return {};
        }

        [[nodiscard]] std::expected<void, FLocalIpcError> WriteAllFd(int Fd, std::string_view Bytes)
        {
            while (!Bytes.empty())
            {
                const ssize_t Written = ::write(Fd, Bytes.data(), Bytes.size());
                if (Written < 0)
                {
                    if (errno == EINTR)
                        continue;
                    return std::unexpected(FromErrno(ELocalIpcError::Io, "write", errno));
                }
                if (Written == 0)
                    return std::unexpected(MakeError(ELocalIpcError::Io, "short write"));
                Bytes.remove_prefix(static_cast<std::size_t>(Written));
            }
            return {};
        }

        [[nodiscard]] std::expected<void, FLocalIpcError> WriteMetadataFile(
            const std::filesystem::path& Path, const FInstanceRecord& Record)
        {
            FJsonValue::Object Object;
            Object.emplace("name", FJsonValue(Record.Name));
            Object.emplace("pid", FJsonValue(Record.Pid));
            Object.emplace("schemaVersion", FJsonValue(std::int64_t{1}));
            Object.emplace("socket", FJsonValue(Record.Socket));
            if (Record.StartTime != 0)
                Object.emplace("startTime", FJsonValue(static_cast<std::int64_t>(Record.StartTime)));
            std::string Text;
            try
            {
                Text = FJsonValue(std::move(Object)).Serialize();
            }
            catch (const std::exception& Exception)
            {
                return std::unexpected(MakeError(ELocalIpcError::Protocol, Exception.what()));
            }

            const std::string Temporary = Path.string() + ".tmp-" + std::to_string(::getpid()) + "-" +
                std::to_string(NextTempId.fetch_add(1));
            FUniqueFd Fd(::open(Temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600));
            if (!Fd)
            {
                const int Saved = errno;
                return std::unexpected(FromErrno(ELocalIpcError::Io, "open metadata", Saved));
            }
            if (::fchmod(Fd.Get(), 0600) != 0)
            {
                const int Saved = errno;
                ::unlink(Temporary.c_str());
                return std::unexpected(FromErrno(ELocalIpcError::Permission, "fchmod metadata", Saved));
            }
            if (const auto Written = WriteAllFd(Fd.Get(), Text); !Written)
            {
                ::unlink(Temporary.c_str());
                return std::unexpected(Written.error());
            }
            Fd.Reset();
            if (::rename(Temporary.c_str(), Path.c_str()) != 0)
            {
                const int Saved = errno;
                ::unlink(Temporary.c_str());
                return std::unexpected(FromErrno(ELocalIpcError::Io, "rename metadata", Saved));
            }
            return {};
        }

        [[nodiscard]] std::expected<FInstanceRecord, FLocalIpcError> ReadMetadataFile(const std::filesystem::path& Path)
        {
            FUniqueFd Fd(::open(Path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
            if (!Fd)
            {
                if (errno == ELOOP)
                    return std::unexpected(MakeError(ELocalIpcError::Protocol, "instance metadata is not a regular file"));
                return std::unexpected(FromErrno(ELocalIpcError::NotFound, "open metadata", errno));
            }
            struct stat Status{};
            if (::fstat(Fd.Get(), &Status) != 0)
                return std::unexpected(FromErrno(ELocalIpcError::Io, "stat metadata", errno));
            if (!S_ISREG(Status.st_mode))
                return std::unexpected(MakeError(ELocalIpcError::Protocol, "instance metadata is not a regular file"));
            if (Status.st_uid != ::geteuid())
                return std::unexpected(MakeError(ELocalIpcError::Permission, "instance metadata is owned by another user"));
            if (Status.st_size < 0 || static_cast<std::uint64_t>(Status.st_size) > MaxMetadataBytes)
                return std::unexpected(MakeError(ELocalIpcError::Protocol, "instance metadata is invalid"));

            std::string Text;
            Text.reserve(static_cast<std::size_t>(Status.st_size));
            char Buffer[4096];
            while (true)
            {
                const ssize_t Read = ::read(Fd.Get(), Buffer, sizeof(Buffer));
                if (Read < 0)
                {
                    if (errno == EINTR)
                        continue;
                    return std::unexpected(FromErrno(ELocalIpcError::Io, "read metadata", errno));
                }
                if (Read == 0)
                    break;
                if (Text.size() + static_cast<std::size_t>(Read) > MaxMetadataBytes)
                    return std::unexpected(MakeError(ELocalIpcError::Protocol, "instance metadata is invalid"));
                Text.append(Buffer, static_cast<std::size_t>(Read));
            }

            auto Parsed = FJsonValue::Parse(Text);
            if (!Parsed || !Parsed->IsObject())
                return std::unexpected(MakeError(ELocalIpcError::Protocol, "instance metadata is invalid"));
            const auto& Object = Parsed->AsObject();
            const auto Version = Object.find("schemaVersion");
            const auto Name = Object.find("name");
            const auto Socket = Object.find("socket");
            const auto Pid = Object.find("pid");
            const auto StartTime = Object.find("startTime");
            if (Version == Object.end() || !Version->second.IsInteger() || Version->second.IsUnsignedInteger() ||
                Version->second.AsInteger() != 1 ||
                Name == Object.end() || !Name->second.IsString() ||
                Socket == Object.end() || !Socket->second.IsString() ||
                Pid == Object.end() || !Pid->second.IsInteger() || Pid->second.IsUnsignedInteger() ||
                Pid->second.AsInteger() < 0 ||
                (StartTime != Object.end() &&
                 (!StartTime->second.IsInteger() || StartTime->second.IsUnsignedInteger() ||
                  StartTime->second.AsInteger() < 0)))
            {
                return std::unexpected(MakeError(ELocalIpcError::Protocol, "instance metadata is invalid"));
            }
            return FInstanceRecord{Name->second.AsString(), Socket->second.AsString(), Pid->second.AsInteger(),
                                   StartTime == Object.end() ? 0 : static_cast<std::uint64_t>(StartTime->second.AsInteger())};
        }

        [[nodiscard]] std::expected<void, FLocalIpcError> ProbeOrClearStale(const std::string& Path)
        {
            FUniqueFd Fd(::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
            if (!Fd)
                return std::unexpected(FromErrno(ELocalIpcError::Io, "socket", errno));
            sockaddr_un Address{};
            FLocalIpcError AddressError;
            if (!FillAddress(Address, Path, AddressError))
                return std::unexpected(std::move(AddressError));

            const int Connected = ::connect(Fd.Get(), reinterpret_cast<sockaddr*>(&Address), sizeof(Address));
            int Saved = errno;
            if (Connected == 0)
                return std::unexpected(MakeError(ELocalIpcError::EndpointAlreadyInUse, "socket is already accepting connections"));
            if (Saved == EINPROGRESS || Saved == EAGAIN || Saved == EWOULDBLOCK)
            {
                const FWait Wait = WaitFd(Fd.Get(), POLLOUT, ProbeTimeout);
                if (Wait.Status == EWait::Timeout)
                    return std::unexpected(MakeError(ELocalIpcError::EndpointAlreadyInUse, "socket did not refuse the liveness probe"));
                if (Wait.Status == EWait::Error)
                    return std::unexpected(FromErrno(ELocalIpcError::Io, "poll connect", Wait.SavedErrno));
                int SoError = 0;
                socklen_t Length = sizeof(SoError);
                if (::getsockopt(Fd.Get(), SOL_SOCKET, SO_ERROR, &SoError, &Length) != 0)
                    return std::unexpected(FromErrno(ELocalIpcError::Io, "getsockopt", errno));
                Saved = SoError;
                if (Saved == 0)
                    return std::unexpected(MakeError(ELocalIpcError::EndpointAlreadyInUse, "socket is already accepting connections"));
            }
            Fd.Reset();

            if (Saved == ENOENT)
                return {};
            if (Saved != ECONNREFUSED)
                return std::unexpected(FromErrno(ELocalIpcError::Io, "probe socket", Saved));

            struct stat Status{};
            if (::lstat(Path.c_str(), &Status) != 0)
            {
                if (errno == ENOENT)
                    return {};
                return std::unexpected(FromErrno(ELocalIpcError::Io, "lstat socket", errno));
            }
            if (!S_ISSOCK(Status.st_mode))
                return std::unexpected(MakeError(ELocalIpcError::Io, "socket path exists and is not a socket"));
            if (Status.st_uid != ::geteuid())
                return std::unexpected(MakeError(ELocalIpcError::Permission, "stale socket is owned by another user"));
            if (::unlink(Path.c_str()) != 0 && errno != ENOENT)
                return std::unexpected(FromErrno(ELocalIpcError::Io, "unlink stale socket", errno));
            return {};
        }

        [[nodiscard]] bool SendAll(int Fd, std::string_view Bytes, std::chrono::steady_clock::time_point Deadline, FLocalIpcError& Error)
        {
            while (!Bytes.empty())
            {
                if (std::chrono::steady_clock::now() >= Deadline)
                {
                    Error = MakeError(ELocalIpcError::Timeout, "write timed out");
                    return false;
                }
                const FWait Wait = WaitFd(Fd, POLLOUT, RemainingUntil(Deadline));
                if (Wait.Status == EWait::Timeout)
                {
                    Error = MakeError(ELocalIpcError::Timeout, "write timed out");
                    return false;
                }
                if (Wait.Status == EWait::Error)
                {
                    Error = FromErrno(ELocalIpcError::Io, "poll write", Wait.SavedErrno);
                    return false;
                }
                const ssize_t Written = ::send(Fd, Bytes.data(), Bytes.size(), MSG_NOSIGNAL);
                if (Written < 0)
                {
                    if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                        continue;
                    Error = FromErrno(ELocalIpcError::Io, "send", errno);
                    return false;
                }
                if (Written == 0)
                {
                    Error = MakeError(ELocalIpcError::Io, "socket closed during write");
                    return false;
                }
                Bytes.remove_prefix(static_cast<std::size_t>(Written));
            }
            return true;
        }

        [[nodiscard]] bool JsonEquals(const FJsonValue& Left, const FJsonValue& Right)
        {
            if (Left.Type() != Right.Type())
                return false;
            switch (Left.Type())
            {
                case FJsonValue::EType::Null: return true;
                case FJsonValue::EType::Boolean: return Left.AsBoolean() == Right.AsBoolean();
                case FJsonValue::EType::Integer:
                    if (Left.IsUnsignedInteger() || Right.IsUnsignedInteger())
                    {
                        return Left.IsUnsignedInteger() && Right.IsUnsignedInteger() &&
                               Left.AsUnsignedInteger() == Right.AsUnsignedInteger();
                    }
                    return Left.AsInteger() == Right.AsInteger();
                case FJsonValue::EType::Number: return Left.AsNumber() == Right.AsNumber();
                case FJsonValue::EType::String: return Left.AsString() == Right.AsString();
                case FJsonValue::EType::Array:
                case FJsonValue::EType::Object: return Left.Serialize() == Right.Serialize();
            }
            return false;
        }

        [[nodiscard]] bool WriteResponse(int Fd, std::string_view Payload, const std::atomic<bool>& bStop)
        {
            while (!Payload.empty())
            {
                if (bStop.load())
                    return false;
                pollfd Pfd{};
                Pfd.fd = Fd;
                Pfd.events = POLLOUT;
                const int Ready = ::poll(&Pfd, 1, 200);
                if (Ready < 0)
                {
                    if (errno == EINTR)
                        continue;
                    return false;
                }
                if (Ready == 0)
                {
                    if (bStop.load())
                        return false;
                    continue;
                }
                const ssize_t Written = ::send(Fd, Payload.data(), Payload.size(), MSG_NOSIGNAL);
                if (Written < 0)
                {
                    if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                        continue;
                    return false;
                }
                if (Written == 0)
                    return false;
                Payload.remove_prefix(static_cast<std::size_t>(Written));
            }
            return true;
        }
    }

    struct FLocalIpcServer::FImpl
    {
        ~FImpl() { Stop(); }

        void Stop() noexcept;
        void AcceptLoop();
        void ReapWorkers();
        void Serve(const std::shared_ptr<FConnection>& Connection) noexcept;
        [[nodiscard]] std::optional<std::string> Invoke(std::string_view Frame);

        struct FWorker
        {
            std::thread Thread;
            std::shared_ptr<FConnection> Connection;
        };

        std::once_flag StopOnce;
        std::atomic<bool> bStop{false};
        int ListenFd = -1;
        int WakeRead = -1;
        int WakeWrite = -1;
        int LockFd = -1;
        bool bOwnsSocket = false;
        bool bOwnsMetadata = false;
        dev_t SocketDev = 0;
        ino_t SocketIno = 0;
        dev_t MetaDev = 0;
        ino_t MetaIno = 0;
        bool bSerializeCommands = true;
        std::string Path;
        std::string Name;
        std::filesystem::path MetaPath;
        FLocalIpcHandler Handler;
        FCommandExecutor Executor;
        std::mutex HandlerMutex;
        std::mutex ConnectionMutex;
        std::vector<std::shared_ptr<FConnection>> Connections;
        std::vector<FWorker> Workers;
        std::thread AcceptThread;
    };

    struct FLocalIpcClient::FImpl
    {
        ~FImpl()
        {
            if (Fd >= 0)
                ::close(Fd);
        }

        int Fd = -1;
        std::chrono::milliseconds IoTimeout{5000};
        FFrameCodec Codec{EFrameFormat::Ndjson};
        std::deque<std::string> Pending;
        bool bBroken = false;
    };

    void FLocalIpcServer::FImpl::Stop() noexcept
    {
        std::call_once(StopOnce, [this] {
            bStop.store(true);
            if (WakeWrite >= 0)
            {
                const char Byte = 1;
                while (true)
                {
                    const ssize_t Written = ::write(WakeWrite, &Byte, 1);
                    if (Written >= 0 || errno != EINTR)
                        break;
                }
            }
            if (AcceptThread.joinable())
            {
                if (AcceptThread.get_id() == std::this_thread::get_id())
                    AcceptThread.detach();
                else
                    AcceptThread.join();
            }
            {
                std::lock_guard<std::mutex> Lock(ConnectionMutex);
                for (const auto& Connection : Connections)
                {
                    if (Connection != nullptr && Connection->Fd >= 0)
                        ::shutdown(Connection->Fd, SHUT_RDWR);
                }
            }
            std::vector<std::thread> Pending;
            {
                std::lock_guard<std::mutex> Lock(ConnectionMutex);
                Pending.reserve(Workers.size());
                for (FWorker& Worker : Workers)
                {
                    if (Worker.Thread.joinable())
                        Pending.push_back(std::move(Worker.Thread));
                }
                Workers.clear();
            }
            for (std::thread& Worker : Pending)
            {
                if (!Worker.joinable())
                    continue;
                if (Worker.get_id() == std::this_thread::get_id())
                    Worker.detach();
                else
                    Worker.join();
            }
            {
                std::lock_guard<std::mutex> Lock(ConnectionMutex);
                for (const auto& Connection : Connections)
                {
                    if (Connection != nullptr && Connection->Fd >= 0)
                    {
                        ::close(Connection->Fd);
                        Connection->Fd = -1;
                    }
                }
                Connections.clear();
            }
            if (ListenFd >= 0)
            {
                ::close(ListenFd);
                ListenFd = -1;
            }
            if (WakeRead >= 0)
            {
                ::close(WakeRead);
                WakeRead = -1;
            }
            if (WakeWrite >= 0)
            {
                ::close(WakeWrite);
                WakeWrite = -1;
            }
            if (bOwnsSocket && !Path.empty())
            {
                struct stat Status{};
                if (::lstat(Path.c_str(), &Status) == 0 && Status.st_dev == SocketDev && Status.st_ino == SocketIno)
                    ::unlink(Path.c_str());
            }
            bOwnsSocket = false;
            if (bOwnsMetadata && !MetaPath.empty())
            {
                struct stat Status{};
                if (::lstat(MetaPath.c_str(), &Status) == 0 && Status.st_dev == MetaDev && Status.st_ino == MetaIno)
                    ::unlink(MetaPath.c_str());
            }
            bOwnsMetadata = false;
            if (LockFd >= 0)
            {
                ::close(LockFd);
                LockFd = -1;
            }
        });
    }

    void FLocalIpcServer::FImpl::ReapWorkers()
    {
        std::vector<std::thread> Finished;
        {
            std::lock_guard<std::mutex> Lock(ConnectionMutex);
            for (auto It = Workers.begin(); It != Workers.end();)
            {
                if (It->Connection != nullptr && It->Connection->bDone.load())
                {
                    if (It->Thread.joinable())
                        Finished.push_back(std::move(It->Thread));
                    It = Workers.erase(It);
                }
                else
                    ++It;
            }
        }
        for (std::thread& Worker : Finished)
        {
            if (Worker.joinable())
                Worker.join();
        }
    }

    std::optional<std::string> FLocalIpcServer::FImpl::Invoke(std::string_view Frame)
    {
        std::optional<std::string> Response;
        auto Work = [&] {
            try
            {
                Response = Handler ? Handler(Frame) : std::optional<std::string>{};
            }
            catch (...)
            {
                Response = std::string(InternalErrorBody);
            }
        };
        if (Executor)
            Executor(Work);
        else if (bSerializeCommands)
        {
            std::lock_guard<std::mutex> Lock(HandlerMutex);
            Work();
        }
        else
            Work();
        return Response;
    }

    void FLocalIpcServer::FImpl::Serve(const std::shared_ptr<FConnection>& Connection) noexcept
    {
        struct FGuard
        {
            FImpl* Self = nullptr;
            std::shared_ptr<FConnection> Connection;
            ~FGuard() noexcept
            {
                Connection->bDone.store(true);
                try
                {
                    std::lock_guard<std::mutex> Lock(Self->ConnectionMutex);
                    std::erase_if(Self->Connections, [&](const std::shared_ptr<FConnection>& Item) {
                        return Item == Connection;
                    });
                    if (Connection->Fd >= 0)
                    {
                        ::close(Connection->Fd);
                        Connection->Fd = -1;
                    }
                }
                catch (...)
                {
                }
            }
        } Guard{this, Connection};

        try
        {
            FFrameCodec Codec(EFrameFormat::Ndjson);
            std::string Chunk(65536, '\0');
            while (true)
            {
                {
                    std::lock_guard<std::mutex> Lock(ConnectionMutex);
                    Connection->bBusy = false;
                    if (bStop.load())
                        return;
                }
                pollfd Pfd{};
                Pfd.fd = Connection->Fd;
                Pfd.events = POLLIN;
                const int Ready = ::poll(&Pfd, 1, -1);
                if (Ready < 0)
                {
                    if (errno == EINTR)
                        continue;
                    return;
                }
                if ((Pfd.revents & POLLNVAL) != 0)
                    return;
                {
                    std::lock_guard<std::mutex> Lock(ConnectionMutex);
                    if (bStop.load() && (Pfd.revents & POLLIN) == 0)
                        return;
                    Connection->bBusy = true;
                }
                const ssize_t Read = ::recv(Connection->Fd, Chunk.data(), Chunk.size(), 0);
                if (Read == 0)
                    return;
                if (Read < 0)
                {
                    if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                        continue;
                    return;
                }
                auto Frames = Codec.Feed(std::string_view(Chunk.data(), static_cast<std::size_t>(Read)));
                if (!Frames)
                    return;
                if (Frames->empty())
                    continue;
                for (const std::string& Frame : *Frames)
                {
                    if (bStop.load())
                        return;
                    std::optional<std::string> Response;
                    try
                    {
                        Response = Invoke(Frame);
                    }
                    catch (...)
                    {
                        Response = std::string(InternalErrorBody);
                    }
                    if (!Response.has_value())
                        continue;
                    auto Encoded = Codec.Encode(*Response);
                    std::string Fallback;
                    if (!Encoded)
                    {
                        std::string Id = "null";
                        if (auto Request = FJsonValue::Parse(Frame); Request && Request->IsObject())
                        {
                            if (const auto It = Request->AsObject().find("id");
                                It != Request->AsObject().end())
                            {
                                Id = It->second.Serialize();
                            }
                        }
                        Fallback = R"({"error":{"code":-32603,"message":"Internal error"},"id":)" + Id +
                            R"(,"jsonrpc":"2.0"})" "\n";
                    }
                    const std::string_view Bytes = Encoded ? std::string_view(*Encoded) : std::string_view(Fallback);
                    if (!WriteResponse(Connection->Fd, Bytes, bStop))
                        return;
                }
            }
        }
        catch (...)
        {
        }
    }

    void FLocalIpcServer::FImpl::AcceptLoop()
    {
        while (!bStop.load())
        {
            ReapWorkers();
            pollfd Pfds[2]{};
            Pfds[0].fd = ListenFd;
            Pfds[0].events = POLLIN;
            Pfds[1].fd = WakeRead;
            Pfds[1].events = POLLIN;
            const int Ready = ::poll(Pfds, 2, -1);
            if (Ready < 0)
            {
                if (errno == EINTR)
                    continue;
                break;
            }
            if (bStop.load() || (Pfds[1].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) != 0)
                break;
            if ((Pfds[0].revents & POLLIN) == 0)
                continue;
            while (!bStop.load())
            {
                const int Fd = ::accept4(ListenFd, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
                if (Fd < 0)
                {
                    if (errno == EINTR)
                        continue;
                    if (errno == EMFILE || errno == ENFILE || errno == ENOBUFS || errno == ENOMEM)
                    {
                        std::this_thread::sleep_for(AcceptBackoff);
                        continue;
                    }
                    break;
                }
                ReapWorkers();
                {
                    std::lock_guard<std::mutex> Lock(ConnectionMutex);
                    if (Workers.size() >= MaxConcurrentConnections)
                    {
                        ::close(Fd);
                        std::this_thread::sleep_for(AcceptBackoff);
                        continue;
                    }
                }
                auto Connection = std::make_shared<FConnection>();
                Connection->Fd = Fd;
                {
                    std::lock_guard<std::mutex> Lock(ConnectionMutex);
                    if (bStop.load())
                    {
                        ::close(Fd);
                        Connection->Fd = -1;
                        return;
                    }
                    Connections.push_back(Connection);
                }
                try
                {
                    std::lock_guard<std::mutex> Lock(ConnectionMutex);
                    Workers.push_back(FWorker{});
                    Workers.back().Connection = Connection;
                    Workers.back().Thread = std::thread([this, Connection] { Serve(Connection); });
                }
                catch (...)
                {
                    {
                        std::lock_guard<std::mutex> Lock(ConnectionMutex);
                        std::erase_if(Workers, [&](const FWorker& Worker) {
                            return Worker.Connection == Connection && !Worker.Thread.joinable();
                        });
                        std::erase_if(Connections, [&](const std::shared_ptr<FConnection>& Item) {
                            return Item == Connection;
                        });
                        if (Connection->Fd >= 0)
                        {
                            ::close(Connection->Fd);
                            Connection->Fd = -1;
                        }
                    }
                    std::this_thread::sleep_for(AcceptBackoff);
                    continue;
                }
            }
        }
    }

    FLocalIpcServer::FLocalIpcServer(std::unique_ptr<FImpl> InImpl) noexcept
        : Impl(std::move(InImpl))
    {
    }

    FLocalIpcServer::FLocalIpcServer(FLocalIpcServer&&) noexcept = default;
    FLocalIpcServer& FLocalIpcServer::operator=(FLocalIpcServer&&) noexcept = default;
    FLocalIpcServer::~FLocalIpcServer() = default;

    void FLocalIpcServer::Stop() noexcept
    {
        if (Impl)
            Impl->Stop();
    }

    const std::string& FLocalIpcServer::SocketPath() const noexcept
    {
        static const std::string Empty;
        return Impl ? Impl->Path : Empty;
    }

    const std::string& FLocalIpcServer::InstanceName() const noexcept
    {
        static const std::string Empty;
        return Impl ? Impl->Name : Empty;
    }

    const std::filesystem::path& FLocalIpcServer::MetadataPath() const noexcept
    {
        static const std::filesystem::path Empty;
        return Impl ? Impl->MetaPath : Empty;
    }

    std::expected<FLocalIpcServer, FLocalIpcError> FLocalIpcServer::Start(FLocalIpcServerOptions Options)
    {
        if (!Options.Handler)
            return std::unexpected(MakeError(ELocalIpcError::Protocol, "Handler is required"));
        if (!IsSafeInstanceName(Options.InstanceName))
            return std::unexpected(MakeError(ELocalIpcError::Protocol, "InstanceName is empty or unsafe"));

        const std::filesystem::path Runtime = ResolveRuntimeDirectory(Options.RuntimeDirectory);
        if (const auto Ensured = EnsureRuntimeDirectory(Runtime); !Ensured)
            return std::unexpected(Ensured.error());

        std::string SocketPath;
        if (const std::string* Explicit = NonEmpty(Options.SocketPath))
        {
            if (!std::filesystem::path(*Explicit).is_absolute())
                return std::unexpected(MakeError(ELocalIpcError::Protocol, "SocketPath must be absolute"));
            SocketPath = *Explicit;
        }
        else
        {
            SocketPath = (Runtime / (Options.InstanceName + ".sock")).string();
        }

        sockaddr_un Address{};
        FLocalIpcError AddressError;
        if (!FillAddress(Address, SocketPath, AddressError))
            return std::unexpected(std::move(AddressError));

        if (Options.SocketPath.has_value())
        {
            const std::filesystem::path Parent = std::filesystem::path(SocketPath).parent_path();
            std::error_code Error;
            if (Parent.empty() || !std::filesystem::is_directory(Parent, Error))
                return std::unexpected(MakeError(ELocalIpcError::Io, "socket directory does not exist"));
        }

        const std::filesystem::path LockPath = Runtime / (Options.InstanceName + ".lock");
        FUniqueFd LockFd(::open(LockPath.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600));
        if (!LockFd)
            return std::unexpected(FromErrno(ELocalIpcError::Permission, "open instance lock", errno));
        struct stat LockStatus{};
        if (::fstat(LockFd.Get(), &LockStatus) != 0)
            return std::unexpected(FromErrno(ELocalIpcError::Io, "stat instance lock", errno));
        if (!S_ISREG(LockStatus.st_mode))
            return std::unexpected(MakeError(ELocalIpcError::Protocol, "instance lock is not a regular file"));
        if (LockStatus.st_uid != ::geteuid())
            return std::unexpected(MakeError(ELocalIpcError::Permission, "instance lock is owned by another user"));
        if ((LockStatus.st_mode & 0077) != 0 && ::fchmod(LockFd.Get(), 0600) != 0)
            return std::unexpected(FromErrno(ELocalIpcError::Permission, "chmod instance lock", errno));
        if (::flock(LockFd.Get(), LOCK_EX | LOCK_NB) != 0)
        {
            if (errno == EWOULDBLOCK || errno == EAGAIN)
                return std::unexpected(MakeError(ELocalIpcError::EndpointAlreadyInUse, "instance is already starting"));
            return std::unexpected(FromErrno(ELocalIpcError::Io, "lock instance", errno));
        }

        const std::filesystem::path MetaPath = Runtime / (Options.InstanceName + ".instance.json");
        std::error_code ExistsError;
        if (std::filesystem::exists(MetaPath, ExistsError))
        {
            auto Existing = ReadMetadataFile(MetaPath);
            if (!Existing)
            {
                if (Existing.error().Code != ELocalIpcError::NotFound)
                    return std::unexpected(Existing.error());
            }
            else if (IsInstanceAlive(*Existing))
            {
                return std::unexpected(MakeError(
                    ELocalIpcError::EndpointAlreadyInUse, "instance is already running"));
            }
        }
        else if (ExistsError)
        {
            return std::unexpected(MakeError(ELocalIpcError::Io, ExistsError.message()));
        }

        if (const auto Probe = ProbeOrClearStale(SocketPath); !Probe)
            return std::unexpected(Probe.error());

        FUniqueFd ListenFd(::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
        if (!ListenFd)
            return std::unexpected(FromErrno(ELocalIpcError::Io, "socket", errno));
        struct FOwnedPaths
        {
            std::string Socket;
            std::filesystem::path Meta;
            bool bSocket = false;
            bool bMeta = false;
            bool bDismissed = false;
            ~FOwnedPaths()
            {
                if (bDismissed)
                    return;
                if (bSocket)
                    ::unlink(Socket.c_str());
                if (bMeta)
                    ::unlink(Meta.c_str());
            }
        } Owned{SocketPath, MetaPath, false, false, false};

        if (::bind(ListenFd.Get(), reinterpret_cast<sockaddr*>(&Address), sizeof(Address)) != 0)
        {
            const int Saved = errno;
            if (Saved == EADDRINUSE)
                return std::unexpected(MakeError(ELocalIpcError::EndpointAlreadyInUse, "bind: address already in use"));
            return std::unexpected(FromErrno(ELocalIpcError::Io, "bind", Saved));
        }
        // 只有 bind 成功后的 inode 才属于本次启动；失败路径不能 unlink 探测阶段看到的活 socket。
        Owned.bSocket = true;

        if (::fchmod(ListenFd.Get(), 0600) != 0 && errno != EINVAL && errno != ENOTSUP)
            return std::unexpected(FromErrno(ELocalIpcError::Permission, "fchmod socket", errno));
        if (::chmod(SocketPath.c_str(), 0600) != 0)
            return std::unexpected(FromErrno(ELocalIpcError::Permission, "chmod socket", errno));
        if (::listen(ListenFd.Get(), 128) != 0)
            return std::unexpected(FromErrno(ELocalIpcError::Io, "listen", errno));

        struct stat SocketStatus{};
        if (::lstat(SocketPath.c_str(), &SocketStatus) != 0)
            return std::unexpected(FromErrno(ELocalIpcError::Io, "stat socket", errno));

        FInstanceRecord Record;
        Record.Name = Options.InstanceName;
        Record.Socket = SocketPath;
        Record.Pid = static_cast<std::int64_t>(::getpid());
        Record.StartTime = ReadProcessStartTime(Record.Pid);
        if (const auto Written = WriteMetadataFile(MetaPath, Record); !Written)
            return std::unexpected(Written.error());
        Owned.bMeta = true;
        struct stat MetaStatus{};
        if (::lstat(MetaPath.c_str(), &MetaStatus) != 0)
            return std::unexpected(FromErrno(ELocalIpcError::Io, "stat metadata", errno));

        int Wake[2] = {-1, -1};
        if (::pipe2(Wake, O_CLOEXEC | O_NONBLOCK) != 0)
            return std::unexpected(FromErrno(ELocalIpcError::Io, "pipe", errno));
        FUniqueFd WakeRead(Wake[0]);
        FUniqueFd WakeWrite(Wake[1]);

        auto Impl = std::make_unique<FImpl>();
        Impl->ListenFd = ListenFd.Release();
        Impl->WakeRead = WakeRead.Release();
        Impl->WakeWrite = WakeWrite.Release();
        Impl->bOwnsSocket = true;
        Impl->bOwnsMetadata = true;
        Impl->SocketDev = SocketStatus.st_dev;
        Impl->SocketIno = SocketStatus.st_ino;
        Impl->MetaDev = MetaStatus.st_dev;
        Impl->MetaIno = MetaStatus.st_ino;
        Impl->LockFd = LockFd.Release();
        Impl->bSerializeCommands = Options.bSerializeCommands;
        Impl->Path = SocketPath;
        Impl->Name = Options.InstanceName;
        Impl->MetaPath = MetaPath;
        Impl->Handler = std::move(Options.Handler);
        if (Options.Executor.has_value() && *Options.Executor)
            Impl->Executor = std::move(*Options.Executor);
        Owned.bDismissed = true;
        try
        {
            FImpl* const Raw = Impl.get();
            Impl->AcceptThread = std::thread([Raw] { Raw->AcceptLoop(); });
        }
        catch (...)
        {
            return std::unexpected(MakeError(ELocalIpcError::Io, "failed to start accept thread"));
        }
        return FLocalIpcServer(std::move(Impl));
    }

    FLocalIpcClient::FLocalIpcClient(std::unique_ptr<FImpl> InImpl) noexcept
        : Impl(std::move(InImpl))
    {
    }

    FLocalIpcClient::FLocalIpcClient(FLocalIpcClient&&) noexcept = default;
    FLocalIpcClient& FLocalIpcClient::operator=(FLocalIpcClient&&) noexcept = default;
    FLocalIpcClient::~FLocalIpcClient() = default;

    std::expected<FLocalIpcClient, FLocalIpcError> FLocalIpcClient::Connect(
        std::string SocketPath, std::chrono::milliseconds Timeout)
    {
        FUniqueFd Fd(::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
        if (!Fd)
            return std::unexpected(FromErrno(ELocalIpcError::Io, "socket", errno));
        sockaddr_un Address{};
        FLocalIpcError AddressError;
        if (!FillAddress(Address, SocketPath, AddressError))
            return std::unexpected(std::move(AddressError));
        const int Connected = ::connect(Fd.Get(), reinterpret_cast<sockaddr*>(&Address), sizeof(Address));
        if (Connected != 0)
        {
            const int Saved = errno;
            if (Saved != EINPROGRESS && Saved != EAGAIN && Saved != EWOULDBLOCK)
                return std::unexpected(FromErrno(ELocalIpcError::Unavailable, "connect", Saved));
            const FWait Wait = WaitFd(Fd.Get(), POLLOUT, Timeout);
            if (Wait.Status == EWait::Timeout)
                return std::unexpected(MakeError(ELocalIpcError::Timeout, "connect timed out"));
            if (Wait.Status == EWait::Error)
                return std::unexpected(FromErrno(ELocalIpcError::Io, "poll connect", Wait.SavedErrno));
            int SoError = 0;
            socklen_t Length = sizeof(SoError);
            if (::getsockopt(Fd.Get(), SOL_SOCKET, SO_ERROR, &SoError, &Length) != 0)
                return std::unexpected(FromErrno(ELocalIpcError::Io, "getsockopt", errno));
            if (SoError != 0)
                return std::unexpected(FromErrno(ELocalIpcError::Unavailable, "connect", SoError));
        }

        auto Impl = std::make_unique<FImpl>();
        Impl->Fd = Fd.Release();
        Impl->IoTimeout = Timeout.count() < 0 ? std::chrono::milliseconds::zero() : Timeout;
        return FLocalIpcClient(std::move(Impl));
    }

    std::expected<FJsonValue, FLocalIpcError> FLocalIpcClient::Call(
        std::string_view Method, const FJsonValue* Params, std::optional<std::chrono::milliseconds> Timeout)
    {
        if (Impl == nullptr || Impl->Fd < 0 || Impl->bBroken)
            return std::unexpected(MakeError(ELocalIpcError::Io, "client is not connected"));
        const auto Budget = Timeout.has_value() ? *Timeout : Impl->IoTimeout;
        const auto Deadline = std::chrono::steady_clock::now() +
            (Budget.count() < 0 ? std::chrono::milliseconds::zero() : Budget);
        auto Fail = [&](FLocalIpcError Error) -> std::expected<FJsonValue, FLocalIpcError> {
            Close();
            return std::unexpected(std::move(Error));
        };
        try
        {
            if (!IsValidUtf8(Method))
                return std::unexpected(MakeError(ELocalIpcError::Protocol, "method is not valid UTF-8"));
            if (Params != nullptr && !JsonStringsAreValidUtf8(*Params))
                return std::unexpected(MakeError(ELocalIpcError::Protocol, "params contain invalid UTF-8"));
            const std::int64_t IdValue = NextRequestId.fetch_add(1);
            const FJsonValue Id(IdValue);
            FJsonValue::Object Request;
            Request.emplace("id", Id);
            Request.emplace("jsonrpc", FJsonValue("2.0"));
            Request.emplace("method", FJsonValue(std::string(Method)));
            if (Params != nullptr)
                Request.emplace("params", *Params);
            const std::string Text = FJsonValue(std::move(Request)).Serialize();
            auto Encoded = Impl->Codec.Encode(Text);
            if (!Encoded)
            {
                const auto Code = Encoded.error().Message == "frame exceeds limit"
                                      ? ELocalIpcError::FrameTooLarge
                                      : ELocalIpcError::Protocol;
                return std::unexpected(MakeError(Code, Encoded.error().Message));
            }
            FLocalIpcError WriteError;
            if (!SendAll(Impl->Fd, *Encoded, Deadline, WriteError))
                return Fail(std::move(WriteError));

            while (true)
            {
                std::string Frame;
                if (!Impl->Pending.empty())
                {
                    Frame = std::move(Impl->Pending.front());
                    Impl->Pending.pop_front();
                }
                else
                {
                    if (std::chrono::steady_clock::now() >= Deadline)
                        return Fail(MakeError(ELocalIpcError::Timeout, "read timed out"));
                    const FWait Wait = WaitFd(Impl->Fd, POLLIN, RemainingUntil(Deadline));
                    if (Wait.Status == EWait::Timeout)
                        return Fail(MakeError(ELocalIpcError::Timeout, "read timed out"));
                    if (Wait.Status == EWait::Error)
                        return Fail(FromErrno(ELocalIpcError::Io, "poll read", Wait.SavedErrno));
                    char Buffer[8192];
                    const ssize_t Read = ::recv(Impl->Fd, Buffer, sizeof(Buffer), 0);
                    if (Read == 0)
                        return Fail(MakeError(ELocalIpcError::Io, "server closed the connection"));
                    if (Read < 0)
                    {
                        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                            continue;
                        return Fail(FromErrno(ELocalIpcError::Io, "recv", errno));
                    }
                    auto Fed = Impl->Codec.Feed(std::string_view(Buffer, static_cast<std::size_t>(Read)));
                    if (!Fed)
                        return Fail(MakeError(ELocalIpcError::Protocol, Fed.error().Message));
                    if (Fed->empty())
                        continue;
                    Frame = std::move(Fed->front());
                    for (std::size_t Index = 1; Index < Fed->size(); ++Index)
                        Impl->Pending.push_back(std::move((*Fed)[Index]));
                }

                auto Parsed = FJsonValue::Parse(Frame);
                if (!Parsed || !Parsed->IsObject())
                    return Fail(MakeError(ELocalIpcError::Protocol, "response is not a JSON object"));
                const auto& Object = Parsed->AsObject();
                const auto Version = Object.find("jsonrpc");
                if (Version == Object.end() || !Version->second.IsString() || Version->second.AsString() != "2.0")
                    return Fail(MakeError(ELocalIpcError::Protocol, "response jsonrpc version is invalid"));
                const auto ResponseId = Object.find("id");
                if (ResponseId == Object.end())
                    return Fail(MakeError(ELocalIpcError::Protocol, "response is missing id"));
                if (ResponseId->second.IsNull())
                {
                    const auto Error = Object.find("error");
                    if (Error != Object.end())
                    {
                        std::string Message = "JSON-RPC error";
                        if (Error->second.IsObject())
                        {
                            const auto& ErrorObject = Error->second.AsObject();
                            if (const auto TextIt = ErrorObject.find("message");
                                TextIt != ErrorObject.end() && TextIt->second.IsString())
                            {
                                Message = TextIt->second.AsString();
                            }
                        }
                        return Fail(MakeError(ELocalIpcError::Protocol, std::move(Message)));
                    }
                    return Fail(MakeError(ELocalIpcError::Protocol, "response id is null"));
                }
                if (!JsonEquals(ResponseId->second, Id))
                    continue;
                if (const auto Error = Object.find("error"); Error != Object.end())
                {
                    std::string Message = "JSON-RPC error";
                    if (Error->second.IsObject())
                    {
                        const auto& ErrorObject = Error->second.AsObject();
                        if (const auto TextIt = ErrorObject.find("message");
                            TextIt != ErrorObject.end() && TextIt->second.IsString())
                        {
                            Message = TextIt->second.AsString();
                        }
                        if (const auto CodeIt = ErrorObject.find("code");
                            CodeIt != ErrorObject.end() && CodeIt->second.IsInteger() &&
                            !CodeIt->second.IsUnsignedInteger())
                        {
                            Message = "JSON-RPC error " + std::to_string(CodeIt->second.AsInteger()) + ": " + Message;
                        }
                    }
                    return std::unexpected(MakeError(ELocalIpcError::Protocol, std::move(Message)));
                }
                const auto Result = Object.find("result");
                if (Result == Object.end())
                    return Fail(MakeError(ELocalIpcError::Protocol, "response is missing result"));
                return Result->second;
            }
        }
        catch (const std::exception& Exception)
        {
            return Fail(MakeError(ELocalIpcError::Protocol, Exception.what()));
        }
    }

    void FLocalIpcClient::Close() noexcept
    {
        if (Impl == nullptr)
            return;
        if (Impl->Fd >= 0)
        {
            ::shutdown(Impl->Fd, SHUT_RDWR);
            ::close(Impl->Fd);
            Impl->Fd = -1;
        }
        Impl->bBroken = true;
        Impl->Pending.clear();
    }

    std::expected<std::string, FLocalIpcError> ResolveInstanceSocket(const FLocalIpcResolveRequest& Request)
    {
        if (const std::string* ConnectPath = NonEmpty(Request.ConnectPath))
            return *ConnectPath;
        if (const std::string* Endpoint = NonEmpty(Request.Endpoint))
            return *Endpoint;

        const std::filesystem::path Runtime = ResolveRuntimeDirectory(Request.RuntimeDirectory);
        if (const std::string* Instance = NonEmpty(Request.InstanceName))
        {
            if (!IsSafeInstanceName(*Instance))
                return std::unexpected(MakeError(ELocalIpcError::Protocol, "InstanceName is empty or unsafe"));
            const auto MetaPath = Runtime / (*Instance + ".instance.json");
            auto Metadata = ReadMetadataFile(MetaPath);
            if (!Metadata)
            {
                if (Metadata.error().Code == ELocalIpcError::NotFound)
                    return std::unexpected(MakeError(ELocalIpcError::NotFound, "instance was not found"));
                return std::unexpected(Metadata.error());
            }
            if (Metadata->Name != *Instance)
                return std::unexpected(MakeError(ELocalIpcError::Protocol, "instance name does not match metadata"));
            if (!IsInstanceAlive(*Metadata) || Metadata->Socket.empty())
                return std::unexpected(MakeError(ELocalIpcError::NotFound, "instance is not running"));
            return Metadata->Socket;
        }

        std::error_code Error;
        if (!std::filesystem::is_directory(Runtime, Error))
            return std::unexpected(MakeError(ELocalIpcError::NotFound, "no live instance"));
        std::vector<std::string> Sockets;
        std::filesystem::directory_iterator Iterator(Runtime, Error);
        const std::filesystem::directory_iterator End;
        if (Error)
            return std::unexpected(MakeError(ELocalIpcError::Io, Error.message()));
        for (; Iterator != End; Iterator.increment(Error))
        {
            if (Error)
                return std::unexpected(MakeError(ELocalIpcError::Io, Error.message()));
            std::error_code StatusError;
            const auto Status = Iterator->symlink_status(StatusError);
            if (StatusError || !std::filesystem::is_regular_file(Status))
                continue;
            const std::string Filename = Iterator->path().filename().string();
            constexpr std::string_view Suffix = ".instance.json";
            if (Filename.size() <= Suffix.size() || !Filename.ends_with(Suffix))
                continue;
            auto Metadata = ReadMetadataFile(Iterator->path());
            if (!Metadata || !IsInstanceAlive(*Metadata) || Metadata->Socket.empty())
                continue;
            Sockets.push_back(std::move(Metadata->Socket));
        }
        if (Sockets.empty())
            return std::unexpected(MakeError(ELocalIpcError::NotFound, "no live instance"));
        if (Sockets.size() > 1)
            return std::unexpected(MakeError(ELocalIpcError::AmbiguousInstance, "multiple live instances"));
        return Sockets.front();
    }
}

#endif
