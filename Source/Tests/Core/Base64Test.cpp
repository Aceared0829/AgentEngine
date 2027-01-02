#include <AgentEngine/Core/Serialization/Base64.h>

#include <array>
#include <cstdio>
#include <string>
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

    AgentEngine::FByteBuffer BytesOf(std::string_view Text)
    {
        AgentEngine::FByteBuffer Bytes;
        for (unsigned char Character : Text)
            Bytes.PushBack(static_cast<std::byte>(Character));
        return Bytes;
    }
}

int main()
{
    using namespace AgentEngine;

    Expect(EncodeBase64({}).empty(), "empty input encodes to empty text");
    {
        auto Decoded = DecodeBase64("");
        Expect(Decoded && Decoded->Empty(), "empty text decodes to empty buffer");
    }

    const char Foob[] = {'Z','m','9','v','Y','g','=','=',0};
    const char Fooba[] = {'Z','m','9','v','Y','m','E','=',0};
    const char Foobar[] = {'Z','m','9','v','Y','m','F','y',0};
    const std::pair<const char*, const char*> Vectors[] = {
        {"f", "Zg=="},
        {"fo", "Zm8="},
        {"foo", "Zm9v"},
        {"foob", Foob},
        {"fooba", Fooba},
        {"foobar", Foobar},
    };
    for (const auto& [Plain, Encoded] : Vectors)
    {
        const FByteBuffer Bytes = BytesOf(Plain);
        Expect(EncodeBase64(Bytes.Span()) == Encoded, "RFC 4648 encode");
        auto Decoded = DecodeBase64(Encoded);
        Expect(Decoded && *Decoded == Bytes, "RFC 4648 decode");
    }

    {
        FByteBuffer All(256);
        for (std::size_t Index = 0; Index < All.Size(); ++Index)
            All[Index] = static_cast<std::byte>(Index);
        const std::string Encoded = EncodeBase64(All.Span());
        auto Decoded = DecodeBase64(Encoded);
        Expect(Decoded && *Decoded == All, "all byte values round-trip");
        Expect(Encoded.size() % 4 == 0, "encoded length is padded to a multiple of 4");
    }

    Expect(!DecodeBase64("Zg").has_value(), "length not multiple of 4 is rejected");
    Expect(!DecodeBase64("Zm9vYg").has_value(), "unpadded input is rejected");
    Expect(!DecodeBase64("Zg=").has_value(), "truncated padding is rejected");
    Expect(!DecodeBase64("Zg=A").has_value(), "padding mixed with data is rejected");
    Expect(!DecodeBase64("====").has_value(), "padding only is rejected");
    Expect(!DecodeBase64("Zm9*").has_value(), "character outside the standard alphabet is rejected");
    Expect(!DecodeBase64("Zg==\n").has_value(), "whitespace is rejected");
    Expect(!DecodeBase64("Zh==").has_value(), "non-zero padding bits are rejected");
    {
        auto Canonical = DecodeBase64("Zg==");
        Expect(Canonical && Canonical->Size() == 1 && (*Canonical)[0] == std::byte{'f'},
               "canonical one-byte quantum is accepted");
    }

    return Failures == 0 ? 0 : 1;
}
