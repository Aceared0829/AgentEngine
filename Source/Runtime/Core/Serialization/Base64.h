#pragma once

#include "../Memory/ByteBuffer.h"

#include <expected>
#include <string>
#include <string_view>

namespace AgentEngine
{
    /** RFC 4648 标准字母表。空输入得到空输出，解码拒绝缺填充和非规范填充位。 */
    [[nodiscard]] std::string EncodeBase64(FByteSpan Bytes);
    [[nodiscard]] std::expected<FByteBuffer, std::string> DecodeBase64(std::string_view Text);
}
