#pragma once

#include "everytwins/everything_client.h"
#include "everytwins/file_identity.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>

namespace everytwins {

struct FullHashValue final {
    static constexpr std::string_view kTypeId = "EveryTwins.Full.v1.BLAKE3-256";
    std::array<std::uint8_t, 32U> bytes{};

    [[nodiscard]] bool operator==(const FullHashValue& other) const noexcept = default;
    [[nodiscard]] std::wstring ToHex() const;
};

enum class FullHashStatus {
    Success,
    InvalidOptions,
    Unavailable,
    AccessDenied,
    UnsupportedFile,
    ChangedDuringScan,
    Cancelled,
    IoError,
};

struct FullHashResult final {
    FullHashStatus status{FullHashStatus::InvalidOptions};
    FullHashValue fingerprint{};
    FileIdentity initial_identity{};
    FileIdentity final_identity{};
    std::uint64_t bytes_read{};
    DWORD error_code{};
    std::wstring message{};

    [[nodiscard]] bool Succeeded() const noexcept {
        return status == FullHashStatus::Success;
    }
};

struct FullHashOptions final {
    std::uint32_t read_buffer_bytes{1U * 1024U * 1024U};
};

using FullHashProgressCallback = std::function<bool(
    std::uint64_t bytes_read,
    std::uint64_t total_bytes)>;

// Streams the complete file through BLAKE3 without loading the file into RAM.
// The same handle's identity is checked before and after the read so a hash is
// never reported as valid for a file version different from the candidate.
class FullFileHasher final {
public:
    explicit FullFileHasher(FullHashOptions options = {});

    [[nodiscard]] FullHashResult Hash(
        const std::filesystem::path& path,
        std::uint64_t expected_size,
        std::stop_token stop_token = {},
        const FullHashProgressCallback& progress_callback = {}) const;

    [[nodiscard]] FullHashResult Hash(
        const FileMetadata& candidate,
        std::stop_token stop_token = {},
        const FullHashProgressCallback& progress_callback = {}) const;

private:
    [[nodiscard]] FullHashResult HashInternal(
        const std::filesystem::path& path,
        std::uint64_t expected_size,
        const FILETIME* expected_modified_time,
        std::stop_token stop_token,
        const FullHashProgressCallback& progress_callback) const;

    FullHashOptions options_{};
};

} // namespace everytwins
