#pragma once

#include <cstddef>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace AgentEngine
{
    enum class EFrameFormat
    {
        Ndjson,
        ContentLength,
    };

    struct FFrameError
    {
        std::string Message;
    };

    /** 单帧载荷上限。超过后解码器进入失败态，后续输入继续被拒绝且不再增长缓冲。 */
    inline constexpr std::size_t DefaultMaxFrameBytes = 16u * 1024u * 1024u;

    /**
     * 可分片的帧编解码器。NDJSON 一帧一行，空行忽略；Content-Length 使用
     * `Content-Length: N\\r\\n\\r\\n` 加正好 N 个字节。不是线程安全的。
     */
    class FFrameCodec
    {
    public:
        explicit FFrameCodec(EFrameFormat Format, std::size_t MaxFrameBytes = DefaultMaxFrameBytes);

        [[nodiscard]] std::expected<std::vector<std::string>, FFrameError> Feed(std::string_view Bytes);

        [[nodiscard]] std::expected<std::string, FFrameError> Encode(std::string_view Payload) const;

    private:
        [[nodiscard]] std::expected<std::vector<std::string>, FFrameError> Fail(std::string Message);
        [[nodiscard]] std::expected<std::vector<std::string>, FFrameError> FeedNdjson(std::string_view Bytes);
        [[nodiscard]] std::expected<std::vector<std::string>, FFrameError> FeedContentLength(std::string_view Bytes);

        EFrameFormat FormatKind;
        std::size_t MaxBytes = DefaultMaxFrameBytes;
        bool bFailed = false;
        bool bInBody = false;
        std::size_t BodySize = 0;
        std::string Buffer;
        std::string Failure = "decoder failed";
    };
}
