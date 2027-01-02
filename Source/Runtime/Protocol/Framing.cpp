#include <AgentEngine/Protocol/Framing.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <charconv>
#include <optional>
#include <utility>

namespace AgentEngine
{
    namespace
    {
        constexpr std::size_t HeaderLimitBytes = 8192;

        [[nodiscard]] std::string_view Trim(std::string_view Text) noexcept
        {
            while (!Text.empty() && (Text.front() == ' ' || Text.front() == '\t'))
                Text.remove_prefix(1);
            while (!Text.empty() && (Text.back() == ' ' || Text.back() == '\t'))
                Text.remove_suffix(1);
            return Text;
        }

        [[nodiscard]] bool EqualsIgnoreCase(std::string_view Left, std::string_view Right) noexcept
        {
            if (Left.size() != Right.size())
                return false;
            for (std::size_t Index = 0; Index < Left.size(); ++Index)
            {
                const auto A = static_cast<unsigned char>(Left[Index]);
                const auto B = static_cast<unsigned char>(Right[Index]);
                if (std::tolower(A) != std::tolower(B))
                    return false;
            }
            return true;
        }

        [[nodiscard]] std::optional<std::uint64_t> ParseLength(std::string_view Text, std::string& Error)
        {
            if (Text.empty() || !std::isdigit(static_cast<unsigned char>(Text.front())))
            {
                Error = "invalid content-length header";
                return std::nullopt;
            }
            std::uint64_t Value = 0;
            const char* const Begin = Text.data();
            const char* const End = Text.data() + Text.size();
            const auto [Pointer, Code] = std::from_chars(Begin, End, Value);
            if (Code != std::errc{} || Pointer != End)
            {
                Error = "invalid content-length header";
                return std::nullopt;
            }
            return Value;
        }

        [[nodiscard]] std::optional<std::uint64_t> ParseHeader(std::string_view Header, std::string& Error)
        {
            std::optional<std::uint64_t> Length;
            std::size_t Cursor = 0;
            if (Header.empty())
            {
                Error = "invalid content-length header";
                return std::nullopt;
            }
            while (Cursor <= Header.size())
            {
                const std::size_t End = Header.find("\r\n", Cursor);
                const std::string_view Line = Header.substr(Cursor, End == std::string_view::npos ? std::string_view::npos : End - Cursor);
                if (End == std::string_view::npos)
                    Cursor = Header.size() + 1;
                else
                    Cursor = End + 2;
                if (Line.empty())
                {
                    Error = "invalid content-length header";
                    return std::nullopt;
                }
                const std::size_t Colon = Line.find(':');
                if (Colon == std::string_view::npos)
                {
                    Error = "invalid content-length header";
                    return std::nullopt;
                }
                if (Line.find_first_of("\r\n") != std::string_view::npos)
                {
                    Error = "invalid content-length header";
                    return std::nullopt;
                }
                const std::string_view Name = Trim(Line.substr(0, Colon));
                const std::string_view Value = Trim(Line.substr(Colon + 1));
                if (Name.empty())
                {
                    Error = "invalid content-length header";
                    return std::nullopt;
                }
                if (!EqualsIgnoreCase(Name, "Content-Length"))
                    continue;
                if (Length.has_value())
                {
                    Error = "invalid content-length header";
                    return std::nullopt;
                }
                Length = ParseLength(Value, Error);
                if (!Length.has_value())
                    return std::nullopt;
            }
            if (!Length.has_value())
            {
                Error = "invalid content-length header";
                return std::nullopt;
            }
            return Length;
        }
    }

    FFrameCodec::FFrameCodec(EFrameFormat Format, std::size_t MaxFrameBytes)
        : FormatKind(Format)
        , MaxBytes(MaxFrameBytes)
    {
    }

    std::expected<std::vector<std::string>, FFrameError> FFrameCodec::Fail(std::string Message)
    {
        bFailed = true;
        bInBody = false;
        BodySize = 0;
        Buffer.clear();
        Buffer.shrink_to_fit();
        Failure = Message.empty() ? "decoder failed" : std::move(Message);
        return std::unexpected(FFrameError{Failure});
    }

    std::expected<std::vector<std::string>, FFrameError> FFrameCodec::Feed(std::string_view Bytes)
    {
        if (bFailed)
            return std::unexpected(FFrameError{Failure});
        if (FormatKind == EFrameFormat::Ndjson)
            return FeedNdjson(Bytes);
        return FeedContentLength(Bytes);
    }

    std::expected<std::string, FFrameError> FFrameCodec::Encode(std::string_view Payload) const
    {
        if (Payload.size() > MaxBytes)
            return std::unexpected(FFrameError{"frame exceeds limit"});
        if (FormatKind == EFrameFormat::Ndjson)
        {
            if (Payload.find('\n') != std::string_view::npos || Payload.find('\r') != std::string_view::npos)
                return std::unexpected(FFrameError{"NDJSON payload contains a line break"});
            std::string Out;
            Out.reserve(Payload.size() + 1);
            Out.assign(Payload);
            Out.push_back('\n');
            return Out;
        }
        std::string Out = "Content-Length: ";
        Out += std::to_string(Payload.size());
        Out += "\r\n\r\n";
        Out.append(Payload);
        return Out;
    }

    std::expected<std::vector<std::string>, FFrameError> FFrameCodec::FeedNdjson(std::string_view Bytes)
    {
        std::vector<std::string> Frames;
        for (const char Byte : Bytes)
        {
            if (Byte == '\n')
            {
                if (!Buffer.empty() && Buffer.back() == '\r')
                    Buffer.pop_back();
                if (!Buffer.empty())
                    Frames.push_back(std::exchange(Buffer, std::string{}));
                continue;
            }
            if (Buffer.size() >= MaxBytes && !(Byte == '\r' && Buffer.size() == MaxBytes))
                return Fail("frame exceeds limit");
            Buffer.push_back(Byte);
        }
        return Frames;
    }

    std::expected<std::vector<std::string>, FFrameError> FFrameCodec::FeedContentLength(std::string_view Bytes)
    {
        std::vector<std::string> Frames;
        std::size_t Offset = 0;
        while (true)
        {
            if (!bInBody)
            {
                const std::size_t Separator = Buffer.find("\r\n\r\n");
                if (Separator == std::string::npos)
                {
                    if (Offset >= Bytes.size())
                        break;
                    if (Buffer.size() >= HeaderLimitBytes)
                        return Fail("frame header exceeds limit");
                    const std::size_t Take = std::min(HeaderLimitBytes - Buffer.size(), Bytes.size() - Offset);
                    if (Take == 0)
                        return Fail("frame header exceeds limit");
                    Buffer.append(Bytes.data() + Offset, Take);
                    Offset += Take;
                    continue;
                }
                std::string Error;
                const auto Length = ParseHeader(std::string_view(Buffer).substr(0, Separator), Error);
                if (!Length.has_value())
                    return Fail(std::move(Error));
                if (*Length > MaxBytes)
                    return Fail("frame exceeds limit");
                std::string Rest = Buffer.substr(Separator + 4);
                Buffer = std::move(Rest);
                BodySize = static_cast<std::size_t>(*Length);
                bInBody = true;
            }

            if (Buffer.size() >= BodySize)
            {
                Frames.emplace_back(Buffer, 0, BodySize);
                Buffer.erase(0, BodySize);
                bInBody = false;
                BodySize = 0;
                continue;
            }
            if (Offset >= Bytes.size())
                break;
            const std::size_t Need = BodySize - Buffer.size();
            const std::size_t Take = std::min(Need, Bytes.size() - Offset);
            Buffer.append(Bytes.data() + Offset, Take);
            Offset += Take;
        }
        return Frames;
    }
}
