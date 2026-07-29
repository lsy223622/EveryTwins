#pragma once

#include <array>
#include <cstdint>

#include <windows.h>

namespace everytwins {

struct FileIdentity final {
    std::uint64_t size{};
    FILETIME modified_time{};
    std::uint64_t volume_serial{};
    std::array<std::uint8_t, 16U> file_id{};

    [[nodiscard]] bool IsSameFileVersion(const FileIdentity& other) const noexcept;
};

} // namespace everytwins
