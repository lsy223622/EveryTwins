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
    // These come from FILE_STANDARD_INFO on the same opened handle as the
    // version identity. They describe the physical file rather than a path.
    std::uint32_t link_count{};
    std::uint64_t allocation_size{};

    [[nodiscard]] bool IsSameFileVersion(const FileIdentity& other) const noexcept;
    [[nodiscard]] bool IsSamePhysicalFile(const FileIdentity& other) const noexcept;
};

} // namespace everytwins
