#include <AgentEngine/Core/Memory/ByteBuffer.h>

#include <array>
#include <cstddef>
#include <cstdio>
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
}

int main()
{
    using namespace AgentEngine;

    {
        FByteBuffer Empty;
        Expect(Empty.Empty() && Empty.Size() == 0, "default buffer is empty");
        Expect(Empty.Span().empty(), "empty buffer has empty span");
    }

    {
        const std::array<std::byte, 3> Bytes{std::byte{1}, std::byte{2}, std::byte{3}};
        FByteBuffer Buffer{FByteSpan(Bytes)};
        Expect(Buffer.Size() == 3 && !Buffer.Empty(), "span constructor copies bytes");
        Expect(Buffer[0] == std::byte{1} && Buffer[2] == std::byte{3}, "indexing exposes bytes");
        Expect(Buffer.Span().size() == 3 && Buffer.Span().data() == Buffer.Data(), "span views storage");

        FByteBuffer Other;
        Other.Append(Buffer.Span());
        Expect(Other == Buffer, "append copies bytes and equality compares content");
        Other.PushBack(std::byte{4});
        Other.Resize(2);
        Expect(Other.Size() == 2 && Other[1] == std::byte{2}, "resize truncates storage");
        Other.Clear();
        Expect(Other.Empty(), "clear removes all bytes");
    }

    {
        std::vector<std::byte> Source{std::byte{9}, std::byte{8}};
        FByteBuffer Buffer(std::move(Source));
        Expect(Buffer.Size() == 2 && Buffer[0] == std::byte{9}, "vector move constructor");
        Buffer.MutableSpan()[0] = std::byte{7};
        Expect(Buffer[0] == std::byte{7}, "mutable span mutates storage");
        auto& Vector = Buffer.Vector();
        Expect(Vector.size() == 2, "vector accessor exposes container");
    }

    {
        const std::array<std::byte, 3> Bytes{std::byte{1}, std::byte{2}, std::byte{3}};
        FByteBuffer Buffer{FByteSpan(Bytes)};
        Buffer.Append(Buffer);
        Expect(Buffer.Size() == 6 && Buffer[0] == std::byte{1} && Buffer[5] == std::byte{3},
               "self append duplicates bytes safely");
        Buffer.Append(Buffer.Span());
        Expect(Buffer.Size() == 12 && Buffer[6] == std::byte{1} && Buffer[11] == std::byte{3},
               "overlapping span append duplicates bytes safely");
    }

    return Failures == 0 ? 0 : 1;
}
