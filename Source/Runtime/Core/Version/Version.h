#pragma once

#include <compare>
#include <cstdint>
#include <string_view>

namespace AgentEngine
{
    struct VersionInfo
    {
        std::uint32_t Major = 0;
        std::uint32_t Minor = 0;
        std::uint32_t Patch = 0;

        constexpr auto operator<=>(const VersionInfo&) const noexcept = default;
    };

    // The returned view is valid for the lifetime of the library.
    [[nodiscard]] std::string_view GetVersion() noexcept;

    [[nodiscard]] VersionInfo GetVersionInfo() noexcept;
}
