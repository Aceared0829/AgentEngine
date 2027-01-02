#include "Base64.h"

namespace AgentEngine
{
    namespace
    {
        constexpr char Alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

        int DecodeSymbol(char Character)
        {
            if (Character >= 'A' && Character <= 'Z')
                return Character - 'A';
            if (Character >= 'a' && Character <= 'z')
                return Character - 'a' + 26;
            if (Character >= '0' && Character <= '9')
                return Character - '0' + 52;
            if (Character == '+')
                return 62;
            if (Character == '/')
                return 63;
            return -1;
        }
    }

    std::string EncodeBase64(FByteSpan Bytes)
    {
        std::string Text;
        Text.reserve(((Bytes.size() + 2) / 3) * 4);
        std::size_t Index = 0;
        while (Index + 3 <= Bytes.size())
        {
            const unsigned Value = (static_cast<unsigned>(Bytes[Index]) << 16) |
                                   (static_cast<unsigned>(Bytes[Index + 1]) << 8) |
                                   static_cast<unsigned>(Bytes[Index + 2]);
            Text.push_back(Alphabet[(Value >> 18) & 63]);
            Text.push_back(Alphabet[(Value >> 12) & 63]);
            Text.push_back(Alphabet[(Value >> 6) & 63]);
            Text.push_back(Alphabet[Value & 63]);
            Index += 3;
        }

        const std::size_t Remain = Bytes.size() - Index;
        if (Remain == 1)
        {
            const unsigned Value = static_cast<unsigned>(Bytes[Index]) << 16;
            Text.push_back(Alphabet[(Value >> 18) & 63]);
            Text.push_back(Alphabet[(Value >> 12) & 63]);
            Text.push_back('=');
            Text.push_back('=');
        }
        else if (Remain == 2)
        {
            const unsigned Value = (static_cast<unsigned>(Bytes[Index]) << 16) |
                                   (static_cast<unsigned>(Bytes[Index + 1]) << 8);
            Text.push_back(Alphabet[(Value >> 18) & 63]);
            Text.push_back(Alphabet[(Value >> 12) & 63]);
            Text.push_back(Alphabet[(Value >> 6) & 63]);
            Text.push_back('=');
        }
        return Text;
    }

    std::expected<FByteBuffer, std::string> DecodeBase64(std::string_view Text)
    {
        if (Text.empty())
            return FByteBuffer{};
        if (Text.size() % 4 != 0)
            return std::unexpected("base64 length must be a multiple of 4");

        std::size_t Padding = 0;
        if (Text.ends_with("=="))
            Padding = 2;
        else if (Text.ends_with('='))
            Padding = 1;

        FByteBuffer Bytes;
        Bytes.Reserve(Text.size() / 4 * 3);
        for (std::size_t Index = 0; Index < Text.size(); Index += 4)
        {
            const bool bLast = Index + 4 == Text.size();
            const std::size_t GroupPadding = bLast ? Padding : 0;
            if (!bLast && (Text[Index] == '=' || Text[Index + 1] == '=' ||
                           Text[Index + 2] == '=' || Text[Index + 3] == '='))
                return std::unexpected("base64 padding is invalid");

            int Symbols[4] = {};
            for (std::size_t Offset = 0; Offset < 4 - GroupPadding; ++Offset)
            {
                Symbols[Offset] = DecodeSymbol(Text[Index + Offset]);
                if (Symbols[Offset] < 0)
                    return std::unexpected("base64 contains an invalid character");
            }
            for (std::size_t Offset = 4 - GroupPadding; Offset < 4; ++Offset)
            {
                if (Text[Index + Offset] != '=')
                    return std::unexpected("base64 padding is invalid");
            }
            if (GroupPadding == 2 && (Symbols[1] & 0x0F) != 0)
                return std::unexpected("base64 has non-zero padding bits");
            if (GroupPadding == 1 && (Symbols[2] & 0x03) != 0)
                return std::unexpected("base64 has non-zero padding bits");

            Bytes.PushBack(static_cast<std::byte>((Symbols[0] << 2) | (Symbols[1] >> 4)));
            if (GroupPadding < 2)
                Bytes.PushBack(static_cast<std::byte>((Symbols[1] << 4) | (Symbols[2] >> 2)));
            if (GroupPadding == 0)
                Bytes.PushBack(static_cast<std::byte>((Symbols[2] << 6) | Symbols[3]));
        }
        return Bytes;
    }
}
