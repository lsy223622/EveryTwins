#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <windows.h>

namespace everytwins {

struct EverythingVersion final {
    std::uint32_t major{};
    std::uint32_t minor{};
    std::uint32_t revision{};
    std::uint32_t build{};

    [[nodiscard]] bool MeetsMinimumRequirement() const noexcept;
    [[nodiscard]] std::wstring ToString() const;
};

struct EverythingCapabilities final {
    EverythingVersion version{};
    std::wstring instance_name{};
    std::uint32_t ipc_pipe_version{};
    bool supports_modern_dupe{};
    bool supports_fast_size_sort{};
    bool supports_paged_results{};
};

enum class ScanOrder {
    SizeDescending,
    SizeAscending,
};

struct QueryOptions final {
    std::uint64_t minimum_size_bytes{1024ULL * 1024ULL};
    std::vector<std::filesystem::path> include_paths{};
    std::vector<std::filesystem::path> exclude_paths{};
    ScanOrder scan_order{ScanOrder::SizeDescending};
};

struct EverythingConnectionOptions final {
    // An empty list preserves product behavior: try the default instance and
    // then the Everything 1.5a instance. Non-empty lists are useful for
    // diagnostics and deterministic IPC failure tests.
    std::vector<std::wstring> instance_names{};
};

struct FileMetadata final {
    std::filesystem::path path{};
    std::uint64_t size{};
    FILETIME modified_time{};
    DWORD attributes{};
    std::size_t query_sequence{};
};

struct QueryStatistics final {
    std::wstring search_expression{};
    std::uint64_t native_result_count{};
    std::uint64_t file_result_count{};
    std::uint64_t emitted_candidate_count{};
    std::uint64_t skipped_outside_scope_count{};
    std::uint64_t skipped_root_result_count{};
    std::uint64_t skipped_reparse_point_count{};
    std::uint64_t skipped_unsupported_volume_count{};
    std::uint64_t skipped_invalid_result_count{};
    bool callback_stopped{};
};

enum class EverythingErrorCode {
    None,
    IpcUnavailable,
    VersionTooOld,
    InvalidOptions,
    QueryFailed,
    QuerySnapshotChanged,
};

struct EverythingError final {
    EverythingErrorCode code{EverythingErrorCode::None};
    DWORD sdk_error{};
    std::wstring message{};
};

using CandidateCallback = std::function<bool(const FileMetadata&)>;

class EverythingClient final {
public:
    ~EverythingClient();

    EverythingClient() = default;
    EverythingClient(const EverythingClient&) = delete;
    EverythingClient& operator=(const EverythingClient&) = delete;

    bool Connect(
        EverythingCapabilities& capabilities,
        EverythingError& error,
        const EverythingConnectionOptions& options = {});

    bool EnumerateSizeDuplicateCandidates(
        const QueryOptions& options,
        const CandidateCallback& on_candidate,
        QueryStatistics& statistics,
        EverythingError& error);

    [[nodiscard]] static std::wstring BuildSearchExpression(const QueryOptions& options);

private:
    std::optional<EverythingCapabilities> capabilities_{};
    void* client_{};
};

} // namespace everytwins
