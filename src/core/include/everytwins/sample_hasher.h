#pragma once

#include "everytwins/everything_client.h"
#include "everytwins/file_identity.h"
#include "everytwins/storage_class.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>

#include <windows.h>

namespace everytwins {

struct SampleHashValue final {
    static constexpr std::string_view kTypeId = "EveryTwins.Sample.v1.BLAKE3-256";
    std::array<std::uint8_t, 32U> bytes{};

    [[nodiscard]] bool operator==(const SampleHashValue& other) const noexcept = default;
    [[nodiscard]] std::wstring ToHex() const;
};

enum class SampleHashStatus {
    Success,
    InvalidOptions,
    Unavailable,
    AccessDenied,
    UnsupportedFile,
    ChangedDuringScan,
    Cancelled,
    IoError,
};

enum class HashCoverage {
    Sampled,
    Full,
};

struct SampleHashOptions final {
    std::uint32_t sample_bytes{64U * 1024U};
    // Production uses the storage-class threshold from hash.md. Tests and
    // benchmarks may set this to make the boundary deterministic.
    std::optional<std::uint64_t> full_read_threshold_override{};
};

struct SampleHashResult final {
    SampleHashStatus status{SampleHashStatus::InvalidOptions};
    HashCoverage coverage{HashCoverage::Sampled};
    StorageClass storage_class{StorageClass::Unknown};
    SampleHashValue fingerprint{};
    FileIdentity initial_identity{};
    FileIdentity final_identity{};
    std::uint64_t bytes_read{};
    DWORD error_code{};
    std::wstring message{};

    [[nodiscard]] bool Succeeded() const noexcept {
        return status == SampleHashStatus::Success;
    }
};

// Reads either one complete small file or five bounded sample windows from one
// handle and verifies the same handle's size, mtime, volume serial and FileId
// after the reads. Large-file samples are domain-separated BLAKE3-256 digests;
// small files return raw full-file BLAKE3-256 with coverage == Full so the full
// verification stage can reuse it without a second read.
class SampleHasher final {
public:
    explicit SampleHasher(SampleHashOptions options = {});

    [[nodiscard]] SampleHashResult Hash(
        const std::filesystem::path& path,
        std::uint64_t expected_size,
        std::stop_token stop_token = {}) const;

    [[nodiscard]] SampleHashResult Hash(
        const FileMetadata& candidate,
        std::stop_token stop_token = {}) const;

private:
    [[nodiscard]] SampleHashResult HashInternal(
        const std::filesystem::path& path,
        std::uint64_t expected_size,
        const FILETIME* expected_modified_time,
        std::stop_token stop_token) const;

    SampleHashOptions options_{};
};

} // namespace everytwins
