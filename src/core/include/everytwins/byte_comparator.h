#pragma once

#include "everytwins/everything_client.h"
#include "everytwins/file_identity.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>

namespace everytwins {

enum class ByteComparisonStatus {
    Success,
    InvalidOptions,
    Unavailable,
    AccessDenied,
    UnsupportedFile,
    ChangedDuringScan,
    Cancelled,
    IoError,
};

enum class ByteComparisonFailedSide {
    None,
    First,
    Second,
};

struct ByteComparisonResult final {
    ByteComparisonStatus status{ByteComparisonStatus::InvalidOptions};
    ByteComparisonFailedSide failed_side{ByteComparisonFailedSide::None};
    bool contents_equal{};
    FileIdentity first_initial_identity{};
    FileIdentity first_final_identity{};
    FileIdentity second_initial_identity{};
    FileIdentity second_final_identity{};
    // This is the number of offsets compared. Two files are read at each
    // offset, so physical I/O can be up to twice this amount.
    std::uint64_t bytes_compared{};
    DWORD error_code{};
    std::wstring message{};

    [[nodiscard]] bool Succeeded() const noexcept {
        return status == ByteComparisonStatus::Success;
    }
};

struct ByteComparisonOptions final {
    std::uint32_t read_buffer_bytes{1U * 1024U * 1024U};
};

using ByteComparisonProgressCallback = std::function<bool(
    std::uint64_t bytes_compared,
    std::uint64_t total_bytes)>;

// Compares two previously full-hashed candidates without loading either into
// memory. Before and after reading, both open handles are checked against the
// exact identities recorded by the full-hash stage; a changed or replaced file
// is never accepted as a byte-for-byte match.
class ByteComparator final {
public:
    explicit ByteComparator(ByteComparisonOptions options = {});

    // Direct comparison uses the metadata snapshot from Everything. It is for
    // small files in byte-for-byte mode, where an intermediate BLAKE3 digest
    // would only add a redundant full-file read.
    [[nodiscard]] ByteComparisonResult Compare(
        const FileMetadata& first,
        const FileMetadata& second,
        std::stop_token stop_token = {},
        const ByteComparisonProgressCallback& progress_callback = {}) const;

    [[nodiscard]] ByteComparisonResult Compare(
        const FileMetadata& first,
        const FileIdentity& expected_first_identity,
        const FileMetadata& second,
        const FileIdentity& expected_second_identity,
        std::stop_token stop_token = {},
        const ByteComparisonProgressCallback& progress_callback = {}) const;

private:
    [[nodiscard]] ByteComparisonResult CompareInternal(
        const FileMetadata& first,
        const FileIdentity* expected_first_identity,
        const FileMetadata& second,
        const FileIdentity* expected_second_identity,
        std::stop_token stop_token,
        const ByteComparisonProgressCallback& progress_callback) const;

    ByteComparisonOptions options_{};
};

} // namespace everytwins
