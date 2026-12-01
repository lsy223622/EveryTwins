#pragma once

#include "everytwins/everything_client.h"
#include "everytwins/full_hasher.h"
#include "everytwins/size_candidate_group.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

namespace everytwins {

// A ScanSession owns the worker-side lifetime of one Everything snapshot,
// candidate grouping pass, and content-verification pass. UI code only starts,
// pauses, resumes, or stops it and receives immutable event snapshots.
enum class ScanState {
    Created,
    Discovering,
    Scanning,
    Paused,
    Cancelling,
    Completed,
    Cancelled,
    Failed,
};

// The UI exposes one mutually exclusive verification choice. Sample and full
// modes reuse a small file's complete first-stage BLAKE3 result; strict mode
// compares small files directly and samples large files before comparison.
enum class VerificationMode {
    MetadataOnly,
    SampleHashOnly,
    FullBlake3,
    ByteForByte,
};

struct ScanOptions final {
    QueryOptions query{};
    std::size_t max_in_memory_group_entries{4096U};
    VerificationMode verification_mode{VerificationMode::FullBlake3};
    bool require_matching_file_names{};
    // Empty in production. Fixture tests can direct session-only metadata
    // spools into a disposable directory and verify their cleanup.
    std::filesystem::path temporary_storage_base_directory{};
};

struct ScanStatistics final {
    QueryStatistics query{};
    GroupingStatistics grouping{};
    std::uint64_t candidate_groups_started{};
    std::uint64_t candidate_groups_completed{};
    std::uint64_t sample_files_hashed{};
    std::uint64_t sample_bytes_read{};
    std::uint64_t sample_failures{};
    std::uint64_t sample_rejected_candidates{};
    std::uint64_t sample_matched_groups{};
    std::uint64_t sample_matched_candidates{};
    std::uint64_t full_hash_files_hashed{};
    std::uint64_t full_hash_reused{};
    std::uint64_t full_hash_bytes_read{};
    std::uint64_t full_hash_failures{};
    std::uint64_t full_hash_rejected_candidates{};
    std::uint64_t byte_comparison_attempts{};
    std::uint64_t byte_comparison_bytes{};
    std::uint64_t byte_comparison_failures{};
    std::uint64_t byte_comparison_rejected_candidates{};
    std::uint64_t metadata_candidate_groups{};
    std::uint64_t metadata_candidate_files{};
    std::uint64_t confirmed_duplicate_groups{};
    std::uint64_t confirmed_duplicate_files{};
    std::uint64_t logical_duplicate_bytes{};
    std::filesystem::path current_path{};
    std::uint64_t current_file_bytes_read{};
    std::uint64_t current_file_total_bytes{};
};

enum class DuplicateVerification {
    SameSizeCandidate,
    SampleHashCandidate,
    FullBlake3,
    ByteForByte,
};

struct DuplicateGroup final {
    std::uint64_t id{};
    std::uint64_t file_size{};
    FullHashValue full_hash{};
    DuplicateVerification verification{DuplicateVerification::FullBlake3};
    std::vector<FileMetadata> files{};
    // Confirmed content-verification stages retain the final same-handle
    // identity for each file at the matching index. Metadata-only and sampled
    // candidate groups may leave this empty; they can still be selected for
    // cleanup when the user explicitly accepts the scan's chosen verification
    // strength, in which case the cleanup path performs current-identity
    // checks and records that choice in the audit log.
    std::vector<FileIdentity> verified_identities{};
    // Captured when a group becomes content-confirmed; cleanup audit records
    // retain this verification instant alongside the later preflight result.
    std::chrono::system_clock::time_point verified_at{};
};

enum class ScanEventKind {
    StateChanged,
    Progress,
    DuplicateConfirmed,
    FileError,
    Completed,
    Failed,
};

struct ScanEvent final {
    ScanEventKind kind{ScanEventKind::Progress};
    ScanState state{ScanState::Created};
    ScanStatistics statistics{};
    std::shared_ptr<const DuplicateGroup> duplicate_group{};
    // FileError events retain the candidate path so a UI can report a
    // recoverable per-file failure without conflating it with session errors.
    std::filesystem::path file_path{};
    std::wstring message{};
};

using ScanEventSink = std::function<void(const ScanEvent&)>;

// The default session source connects to the official Everything SDK3 client.
// Tests may inject a candidate enumerator to exercise session lifecycle
// behavior without contacting a live Everything index.
using ScanCandidateEnumerator = std::function<bool(
    const QueryOptions& options,
    const CandidateCallback& on_candidate,
    std::stop_token stop_token,
    QueryStatistics& statistics,
    EverythingError& error)>;

class ScanSession final {
public:
    ScanSession(
        ScanOptions options,
        ScanEventSink event_sink,
        ScanCandidateEnumerator candidate_enumerator = {});
    ~ScanSession();

    ScanSession(const ScanSession&) = delete;
    ScanSession& operator=(const ScanSession&) = delete;

    [[nodiscard]] bool Start();
    void RequestPause();
    void Resume();
    void RequestStop();

    [[nodiscard]] ScanState state() const;
    [[nodiscard]] ScanStatistics statistics() const;

private:
    struct PendingEvent final {
        ScanEventSink sink{};
        ScanEvent event{};
    };

    void Run(std::stop_token stop_token);
    [[nodiscard]] bool ProcessSizeGroup(
        const SizeCandidateGroup& group,
        std::stop_token stop_token,
        GroupingError& error);
    [[nodiscard]] bool WaitForWorkerPermission(std::stop_token stop_token);
    void SetState(
        ScanState state,
        std::wstring message = {},
        ScanEventKind kind = ScanEventKind::StateChanged);
    void Publish(
        ScanEventKind kind,
        std::wstring message = {},
        std::shared_ptr<const DuplicateGroup> duplicate_group = {},
        std::filesystem::path file_path = {});
    void PublishProgressIfDue(bool force = false);
    void UpdateStatistics(const std::function<void(ScanStatistics&)>& update);
    void Fail(std::wstring message);
    [[nodiscard]] PendingEvent MakeEventLocked(
        ScanEventKind kind,
        std::wstring message = {},
        std::shared_ptr<const DuplicateGroup> duplicate_group = {},
        std::filesystem::path file_path = {}) const;
    void QueueEventLocked(
        ScanEventKind kind,
        std::wstring message = {},
        std::shared_ptr<const DuplicateGroup> duplicate_group = {},
        std::filesystem::path file_path = {});
    void DispatchEvents();

    ScanOptions options_{};
    ScanEventSink event_sink_{};
    ScanCandidateEnumerator candidate_enumerator_{};
    mutable std::mutex mutex_{};
    std::condition_variable_any pause_condition_{};
    std::jthread worker_{};
    ScanState state_{ScanState::Created};
    ScanState state_before_pause_{ScanState::Discovering};
    std::wstring state_message_{};
    ScanStatistics statistics_{};
    std::deque<PendingEvent> pending_events_{};
    bool dispatching_events_{};
    bool pause_requested_{};
    std::uint64_t next_duplicate_group_id_{1U};
    std::chrono::steady_clock::time_point last_progress_publish_{};
};

} // namespace everytwins
