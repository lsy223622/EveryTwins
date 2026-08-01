#pragma once

#include "everytwins/everything_client.h"
#include "everytwins/file_identity.h"
#include "everytwins/full_hasher.h"
#include "everytwins/scan_session.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <stop_token>
#include <string>

namespace everytwins {

// A cleanup request normally comes from a content-confirmed group, in which
// case its stored identity is checked again immediately before any Shell
// operation. The UI may also explicitly construct a user-confirmed request
// for a metadata/sample candidate; that path is separately marked and never
// asserts content equality.
struct RecycleBinCleanupItem final {
    FileMetadata file{};
    DuplicateVerification verification{DuplicateVerification::SameSizeCandidate};
    std::optional<FileIdentity> expected_identity{};
    std::optional<FullHashValue> expected_full_hash{};
    // Every request carries a different path that the user keeps. Byte-for-
    // byte groups compare against it again; Full-BLAKE3 groups re-hash the
    // selected target and at least revalidate the retained file's identity.
    std::optional<FileMetadata> retained_file{};
    std::optional<FileIdentity> retained_identity{};
    // Explicitly set only when the user elects to clean a metadata/sample
    // candidate. Such a request checks the two paths are still ordinary files
    // immediately before recycling, but it makes no content-equality claim.
    bool user_confirmed_candidate{};
};

enum class RecycleBinCleanupStatus {
    ReadyForRecycle,
    Recycled,
    InvalidRequest,
    NotContentConfirmed,
    Unavailable,
    AccessDenied,
    UnsupportedFile,
    ChangedSinceVerification,
    ContentMismatch,
    Cancelled,
    RecycleBinUnavailable,
    ShellFailure,
    AuditFailure,
    IoError,
};

struct RecycleBinCleanupResult final {
    RecycleBinCleanupStatus status{RecycleBinCleanupStatus::InvalidRequest};
    FileIdentity actual_identity{};
    FileIdentity retained_actual_identity{};
    DWORD error_code{};
    HRESULT shell_error{S_OK};
    bool shell_operation_aborted{};
    bool moved_to_recycle_bin{};
    bool audit_written{};
    std::wstring message{};

    [[nodiscard]] bool ReadyForRecycle() const noexcept {
        return status == RecycleBinCleanupStatus::ReadyForRecycle;
    }

    [[nodiscard]] bool Recycled() const noexcept {
        return status == RecycleBinCleanupStatus::Recycled && moved_to_recycle_bin;
    }
};

struct RecycleBinAuditContext final {
    std::wstring session_id{};
    std::chrono::system_clock::time_point verified_at{};
    std::uint64_t selected_estimated_reclaim_before_bytes{};
    std::uint64_t selected_estimated_reclaim_after_bytes{};
};

struct RecycleBinAuditRecord final {
    std::chrono::system_clock::time_point recorded_at{};
    RecycleBinAuditContext context{};
    RecycleBinCleanupItem item{};
    RecycleBinCleanupResult result{};
};

struct RecycleBinAuditPathResult final {
    bool succeeded{};
    std::filesystem::path path{};
    HRESULT error{S_OK};
    std::wstring message{};
};

// Returns no value unless the group has an identity for every file and the
// caller keeps a different path in the same confirmed group.
[[nodiscard]] std::optional<RecycleBinCleanupItem> MakeRecycleBinCleanupItem(
    const DuplicateGroup& group,
    std::size_t target_index,
    std::size_t retained_index);

// Builds a user-authorized cleanup request for a metadata or sample candidate.
// It deliberately has no expected content identity: preflight records current
// identities and audit marks the operation as user-confirmed rather than
// content-confirmed.
[[nodiscard]] std::optional<RecycleBinCleanupItem> MakeUserSelectedRecycleBinCleanupItem(
    const DuplicateGroup& group,
    std::size_t target_index,
    std::size_t retained_index);

// Performs only the deletion precondition check. It never schedules or
// deletes a file, which keeps this routine safe for fixture regression tests.
[[nodiscard]] RecycleBinCleanupResult PreflightRecycleBinCleanup(
    const RecycleBinCleanupItem& item,
    std::stop_token stop_token = {});

// The durable default is a per-user JSONL log beneath LocalAppData. Callers
// may provide another explicit test-only path to ExecuteRecycleBinCleanup.
[[nodiscard]] RecycleBinAuditPathResult GetDefaultRecycleBinAuditLogPath();

// Appends one UTF-8 JSON Lines record. This is exposed so audit serialization
// can be fixture-tested without invoking the Shell recycle operation.
[[nodiscard]] bool AppendRecycleBinAuditRecord(
    const std::filesystem::path& audit_log_path,
    const RecycleBinAuditRecord& record,
    std::wstring& error_message);

// Runs preflight, then asks Windows Shell to recycle one local file using
// FOFX_RECYCLEONDELETE. A missing/unwritable audit destination stops before
// the Shell call; this function never falls back to permanent deletion.
[[nodiscard]] RecycleBinCleanupResult ExecuteRecycleBinCleanup(
    const RecycleBinCleanupItem& item,
    const std::filesystem::path& audit_log_path,
    const RecycleBinAuditContext& audit_context,
    std::stop_token stop_token = {});

} // namespace everytwins
