#pragma once

#include "everytwins/everything_client.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace everytwins {

enum class GroupingErrorCode {
    None,
    InvalidOptions,
    InputOrderViolation,
    TemporaryStorageUnavailable,
    TemporaryStorageFailure,
    TemporaryStorageCorrupt,
};

struct GroupingError final {
    GroupingErrorCode code{GroupingErrorCode::None};
    std::wstring message{};
};

// Owns one session-only directory. It is removed when the last group that
// refers to it goes away; a later session also removes abandoned directories
// belonging to already-exited EveryTwins processes.
class SessionTemporaryStorage final {
public:
    [[nodiscard]] static std::shared_ptr<SessionTemporaryStorage> Create(
        const std::filesystem::path& base_directory,
        GroupingError& error);

    ~SessionTemporaryStorage();

    SessionTemporaryStorage(const SessionTemporaryStorage&) = delete;
    SessionTemporaryStorage& operator=(const SessionTemporaryStorage&) = delete;

    [[nodiscard]] const std::filesystem::path& directory() const noexcept;

private:
    friend class SizeCandidateGroupBuilder;

    explicit SessionTemporaryStorage(std::filesystem::path directory);

    [[nodiscard]] std::filesystem::path AllocateSpoolPath();

    std::filesystem::path directory_{};
    std::atomic<std::uint64_t> next_spool_index_{};
};

struct SpilledGroupData;

// A size-equal candidate group. It may hold a bounded in-memory vector or a
// session-only metadata spool file. The spool is deleted automatically once
// no SizeCandidateGroup references it.
class SizeCandidateGroup final {
public:
    [[nodiscard]] std::uint64_t size() const noexcept;
    [[nodiscard]] std::uint64_t file_count() const noexcept;
    [[nodiscard]] bool is_spilled() const noexcept;

    // Calls on_file in the source order. Returning false from on_file stops
    // iteration without making the group invalid. A false return accompanied
    // by a non-None error means that the metadata spool could not be read.
    [[nodiscard]] bool ForEachFile(
        const CandidateCallback& on_file,
        GroupingError& error) const;

private:
    friend class SizeCandidateGroupBuilder;

    SizeCandidateGroup(
        std::uint64_t size,
        std::vector<FileMetadata> in_memory_files,
        std::shared_ptr<SpilledGroupData> spilled_data,
        std::uint64_t file_count);

    std::uint64_t size_{};
    std::vector<FileMetadata> in_memory_files_{};
    std::shared_ptr<SpilledGroupData> spilled_data_{};
    std::uint64_t file_count_{};
};

struct GroupingOptions final {
    ScanOrder scan_order{ScanOrder::SizeDescending};
    std::size_t max_in_memory_group_entries{4096U};
    std::shared_ptr<SessionTemporaryStorage> temporary_storage{};
};

struct GroupingStatistics final {
    std::uint64_t received_candidate_count{};
    std::uint64_t source_size_group_count{};
    std::uint64_t emitted_group_count{};
    std::uint64_t discarded_singleton_count{};
    std::uint64_t spilled_group_count{};
    std::uint64_t spilled_entry_count{};
    std::uint64_t largest_group_entry_count{};
    std::uint64_t max_in_memory_group_entry_count{};
    bool callback_stopped{};
};

using SizeGroupCallback = std::function<bool(const SizeCandidateGroup&)>;

enum class GroupingOutcome {
    Continue,
    Stop,
    Failed,
};

// Accepts a size-sorted candidate stream and emits each group as soon as the
// size changes. It never reads file contents and only retains one group in
// memory; oversized groups are transparently spooled as metadata.
class SizeCandidateGroupBuilder final {
public:
    explicit SizeCandidateGroupBuilder(GroupingOptions options);
    ~SizeCandidateGroupBuilder();

    SizeCandidateGroupBuilder(const SizeCandidateGroupBuilder&) = delete;
    SizeCandidateGroupBuilder& operator=(const SizeCandidateGroupBuilder&) = delete;

    [[nodiscard]] GroupingOutcome Push(
        const FileMetadata& candidate,
        const SizeGroupCallback& on_group,
        GroupingStatistics& statistics,
        GroupingError& error);

    [[nodiscard]] GroupingOutcome Finish(
        const SizeGroupCallback& on_group,
        GroupingStatistics& statistics,
        GroupingError& error);

private:
    class SpoolWriter;

    [[nodiscard]] GroupingOutcome AppendToCurrentGroup(
        const FileMetadata& candidate,
        GroupingStatistics& statistics,
        GroupingError& error);
    [[nodiscard]] GroupingOutcome FinalizeCurrentGroup(
        const SizeGroupCallback& on_group,
        GroupingStatistics& statistics,
        GroupingError& error);
    [[nodiscard]] bool IsExpectedOrder(std::uint64_t next_size) const noexcept;
    void BeginGroup(std::uint64_t size, GroupingStatistics& statistics);
    void ResetCurrentGroup();

    GroupingOptions options_{};
    bool has_current_group_{};
    std::uint64_t current_size_{};
    std::uint64_t current_group_entry_count_{};
    std::vector<FileMetadata> in_memory_files_{};
    std::unique_ptr<SpoolWriter> spool_writer_{};
};

} // namespace everytwins
