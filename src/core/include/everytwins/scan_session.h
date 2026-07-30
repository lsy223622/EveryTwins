#pragma once

#include "everytwins/everything_client.h"
#include "everytwins/full_hasher.h"
#include "everytwins/size_candidate_group.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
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

// A stronger mode always includes every lower stage. The UI exposes these as
// one mutually exclusive choice so a byte comparison can never run without a
// complete BLAKE3 result and its file-identity snapshot.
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
    std::wstring message{};
};

using ScanEventSink = std::function<void(const ScanEvent&)>;

class ScanSession final {
public:
    ScanSession(ScanOptions options, ScanEventSink event_sink);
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
    void Run(std::stop_token stop_token);
    [[nodiscard]] bool ProcessSizeGroup(
        const SizeCandidateGroup& group,
        std::stop_token stop_token,
        GroupingError& error);
    [[nodiscard]] bool WaitForWorkerPermission(std::stop_token stop_token);
    void SetState(ScanState state, std::wstring message = {});
    void Publish(
        ScanEventKind kind,
        std::wstring message = {},
        std::shared_ptr<const DuplicateGroup> duplicate_group = {});
    void PublishProgressIfDue(bool force = false);
    void UpdateStatistics(const std::function<void(ScanStatistics&)>& update);
    void Fail(std::wstring message);

    ScanOptions options_{};
    ScanEventSink event_sink_{};
    mutable std::mutex mutex_{};
    std::condition_variable_any pause_condition_{};
    std::jthread worker_{};
    ScanState state_{ScanState::Created};
    ScanStatistics statistics_{};
    bool pause_requested_{};
    std::uint64_t next_duplicate_group_id_{1U};
    std::chrono::steady_clock::time_point last_progress_publish_{};
};

} // namespace everytwins
