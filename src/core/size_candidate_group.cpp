#include "everytwins/size_candidate_group.h"
#include "everytwins/localization.h"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <limits>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace everytwins {

namespace {

constexpr std::uint32_t kSpoolMagic = 0x45544753U; // "ETGS"
constexpr std::uint32_t kSpoolVersion = 1U;
constexpr std::uint32_t kMaximumSerializedPathCharacters = 32767U;
constexpr std::streamoff kSpoolEntryCountOffset =
    static_cast<std::streamoff>(sizeof(std::uint32_t) * 2U + sizeof(std::uint64_t));

std::atomic_uint64_t g_session_counter{};

void SetError(GroupingError& error, const GroupingErrorCode code, std::wstring message) {
    error.code = code;
    error.message = std::move(message);
}

template <typename T>
bool WriteValue(std::ostream& stream, const T& value) {
    stream.write(reinterpret_cast<const char*>(&value), static_cast<std::streamsize>(sizeof(value)));
    return static_cast<bool>(stream);
}

template <typename T>
bool ReadValue(std::istream& stream, T& value) {
    stream.read(reinterpret_cast<char*>(&value), static_cast<std::streamsize>(sizeof(value)));
    return static_cast<bool>(stream);
}

bool WriteMetadata(std::ostream& stream, const FileMetadata& metadata, GroupingError& error) {
    const std::wstring path = metadata.path.native();
    if (path.empty() || path.size() > kMaximumSerializedPathCharacters) {
        SetError(
            error,
            GroupingErrorCode::TemporaryStorageFailure,
            Text(TextId::CoreGroupingEmptyPath));
        return false;
    }

    const auto path_length = static_cast<std::uint32_t>(path.size());
    const auto query_sequence = static_cast<std::uint64_t>(metadata.query_sequence);
    if (!WriteValue(stream, metadata.size) ||
        !WriteValue(stream, metadata.modified_time.dwLowDateTime) ||
        !WriteValue(stream, metadata.modified_time.dwHighDateTime) ||
        !WriteValue(stream, metadata.attributes) ||
        !WriteValue(stream, query_sequence) ||
        !WriteValue(stream, path_length)) {
        SetError(error, GroupingErrorCode::TemporaryStorageFailure, Text(TextId::CoreGroupingWriteMetadataFailed));
        return false;
    }

    const auto byte_count = static_cast<std::streamsize>(path.size() * sizeof(wchar_t));
    stream.write(reinterpret_cast<const char*>(path.data()), byte_count);
    if (!stream) {
        SetError(error, GroupingErrorCode::TemporaryStorageFailure, Text(TextId::CoreGroupingWritePathFailed));
        return false;
    }
    return true;
}

bool ReadMetadata(std::istream& stream, FileMetadata& metadata, GroupingError& error) {
    std::uint64_t query_sequence{};
    std::uint32_t path_length{};
    if (!ReadValue(stream, metadata.size) ||
        !ReadValue(stream, metadata.modified_time.dwLowDateTime) ||
        !ReadValue(stream, metadata.modified_time.dwHighDateTime) ||
        !ReadValue(stream, metadata.attributes) ||
        !ReadValue(stream, query_sequence) ||
        !ReadValue(stream, path_length)) {
        SetError(error, GroupingErrorCode::TemporaryStorageCorrupt, Text(TextId::CoreGroupingUnexpectedEnd));
        return false;
    }

    if (path_length == 0U || path_length > kMaximumSerializedPathCharacters ||
        query_sequence > std::numeric_limits<std::size_t>::max()) {
        SetError(error, GroupingErrorCode::TemporaryStorageCorrupt, Text(TextId::CoreGroupingInvalidRecord));
        return false;
    }

    std::vector<wchar_t> path(path_length);
    const auto byte_count = static_cast<std::streamsize>(path.size() * sizeof(wchar_t));
    stream.read(reinterpret_cast<char*>(path.data()), byte_count);
    if (!stream) {
        SetError(error, GroupingErrorCode::TemporaryStorageCorrupt, Text(TextId::CoreGroupingTruncatedPath));
        return false;
    }

    metadata.path = std::filesystem::path(std::wstring(path.data(), path.size()));
    metadata.query_sequence = static_cast<std::size_t>(query_sequence);
    return true;
}

bool IsProcessStillRunning(const std::uint32_t process_id) {
    const HANDLE process = ::OpenProcess(SYNCHRONIZE, FALSE, process_id);
    if (process == nullptr) {
        // Access denied is deliberately treated as alive. The next session
        // must never remove a directory it cannot confidently classify.
        return ::GetLastError() != ERROR_INVALID_PARAMETER;
    }

    const DWORD wait_result = ::WaitForSingleObject(process, 0U);
    ::CloseHandle(process);
    return wait_result == WAIT_TIMEOUT;
}

bool TryParseSessionProcessId(const std::wstring_view name, std::uint32_t& process_id) {
    constexpr std::wstring_view prefix = L"session-";
    if (!name.starts_with(prefix)) {
        return false;
    }

    const std::size_t separator = name.find(L'-', prefix.size());
    if (separator == std::wstring_view::npos || separator == prefix.size()) {
        return false;
    }

    std::uint64_t value{};
    for (const wchar_t character : name.substr(prefix.size(), separator - prefix.size())) {
        if (character < L'0' || character > L'9') {
            return false;
        }
        value = value * 10U + static_cast<std::uint64_t>(character - L'0');
        if (value > std::numeric_limits<std::uint32_t>::max()) {
            return false;
        }
    }
    process_id = static_cast<std::uint32_t>(value);
    return process_id != 0U;
}

void CleanupAbandonedSessions(const std::filesystem::path& base_directory) {
    std::error_code iterator_error;
    std::filesystem::directory_iterator iterator(base_directory, iterator_error);
    const std::filesystem::directory_iterator end{};
    while (!iterator_error && iterator != end) {
        const std::filesystem::directory_entry entry = *iterator;
        iterator.increment(iterator_error);

        std::error_code type_error;
        if (!entry.is_directory(type_error) || type_error) {
            continue;
        }

        std::uint32_t process_id{};
        if (!TryParseSessionProcessId(entry.path().filename().native(), process_id) ||
            IsProcessStillRunning(process_id)) {
            continue;
        }

        std::error_code remove_error;
        std::filesystem::remove_all(entry.path(), remove_error);
    }
}

} // namespace

struct SpilledGroupData final {
    std::shared_ptr<SessionTemporaryStorage> session{};
    std::filesystem::path path{};

    ~SpilledGroupData() {
        std::error_code error;
        std::filesystem::remove(path, error);
    }
};

SessionTemporaryStorage::SessionTemporaryStorage(std::filesystem::path directory)
    : directory_(std::move(directory)) {
}

SessionTemporaryStorage::~SessionTemporaryStorage() {
    std::error_code error;
    std::filesystem::remove_all(directory_, error);
}

std::shared_ptr<SessionTemporaryStorage> SessionTemporaryStorage::Create(
    const std::filesystem::path& base_directory,
    GroupingError& error) {
    error = {};

    std::filesystem::path base = base_directory;
    std::error_code filesystem_error;
    if (base.empty()) {
        base = std::filesystem::temp_directory_path(filesystem_error);
        if (filesystem_error) {
            SetError(error, GroupingErrorCode::TemporaryStorageUnavailable, Text(TextId::CoreGroupingTempDirectoryUnavailable));
            return nullptr;
        }
    }
    base /= L"EveryTwins";

    std::filesystem::create_directories(base, filesystem_error);
    if (filesystem_error) {
        SetError(error, GroupingErrorCode::TemporaryStorageUnavailable, Text(TextId::CoreGroupingCreateTempDirectoryFailed));
        return nullptr;
    }

    CleanupAbandonedSessions(base);

    const std::wstring prefix =
        L"session-" + std::to_wstring(::GetCurrentProcessId()) + L"-" +
        std::to_wstring(::GetTickCount64()) + L"-";
    for (std::uint32_t attempt = 0; attempt != 128U; ++attempt) {
        const std::uint64_t suffix = g_session_counter.fetch_add(1U, std::memory_order_relaxed);
        const std::filesystem::path session_directory = base / (prefix + std::to_wstring(suffix));
        filesystem_error.clear();
        if (std::filesystem::create_directory(session_directory, filesystem_error)) {
            return std::shared_ptr<SessionTemporaryStorage>(new SessionTemporaryStorage(session_directory));
        }
        if (filesystem_error && filesystem_error != std::errc::file_exists) {
            SetError(error, GroupingErrorCode::TemporaryStorageUnavailable, Text(TextId::CoreGroupingCreateSessionDirectoryFailed));
            return nullptr;
        }
    }

    SetError(error, GroupingErrorCode::TemporaryStorageUnavailable, Text(TextId::CoreGroupingUniqueDirectoryFailed));
    return nullptr;
}

const std::filesystem::path& SessionTemporaryStorage::directory() const noexcept {
    return directory_;
}

std::filesystem::path SessionTemporaryStorage::AllocateSpoolPath() {
    return directory_ / (L"size-group-" + std::to_wstring(next_spool_index_++) + L".bin");
}

class SizeCandidateGroupBuilder::SpoolWriter final {
public:
    SpoolWriter(
        std::shared_ptr<SessionTemporaryStorage> session,
        std::filesystem::path path,
        const std::uint64_t group_size,
        GroupingError& error)
        : session_(std::move(session)), path_(std::move(path)), group_size_(group_size), stream_(path_, std::ios::binary | std::ios::trunc) {
        if (!stream_) {
            SetError(error, GroupingErrorCode::TemporaryStorageFailure, Text(TextId::CoreGroupingOpenFileFailed));
            return;
        }
        const std::uint64_t empty_count{};
        if (!WriteValue(stream_, kSpoolMagic) ||
            !WriteValue(stream_, kSpoolVersion) ||
            !WriteValue(stream_, group_size_) ||
            !WriteValue(stream_, empty_count)) {
            SetError(error, GroupingErrorCode::TemporaryStorageFailure, Text(TextId::CoreGroupingInitializeFileFailed));
        }
    }

    ~SpoolWriter() {
        stream_.close();
        if (!completed_) {
            std::error_code error;
            std::filesystem::remove(path_, error);
        }
    }

    [[nodiscard]] bool IsOpen() const noexcept {
        return static_cast<bool>(stream_);
    }

    [[nodiscard]] bool Append(const FileMetadata& metadata, GroupingError& error) {
        if (!stream_) {
            SetError(error, GroupingErrorCode::TemporaryStorageFailure, Text(TextId::CoreGroupingNotWritable));
            return false;
        }
        if (!WriteMetadata(stream_, metadata, error)) {
            return false;
        }
        if (entry_count_ == std::numeric_limits<std::uint64_t>::max()) {
            SetError(error, GroupingErrorCode::TemporaryStorageFailure, Text(TextId::CoreGroupingEntryCountOverflow));
            return false;
        }
        ++entry_count_;
        return true;
    }

    [[nodiscard]] std::shared_ptr<SpilledGroupData> Finish(GroupingError& error) {
        if (!stream_) {
            SetError(error, GroupingErrorCode::TemporaryStorageFailure, Text(TextId::CoreGroupingNotWritable));
            return nullptr;
        }

        stream_.seekp(kSpoolEntryCountOffset);
        if (!WriteValue(stream_, entry_count_)) {
            SetError(error, GroupingErrorCode::TemporaryStorageFailure, Text(TextId::CoreGroupingFinalizeFailed));
            return nullptr;
        }
        stream_.flush();
        if (!stream_) {
            SetError(error, GroupingErrorCode::TemporaryStorageFailure, Text(TextId::CoreGroupingFlushFailed));
            return nullptr;
        }
        stream_.close();
        completed_ = true;

        auto result = std::make_shared<SpilledGroupData>();
        result->session = std::move(session_);
        result->path = std::move(path_);
        return result;
    }

private:
    std::shared_ptr<SessionTemporaryStorage> session_{};
    std::filesystem::path path_{};
    std::uint64_t group_size_{};
    std::uint64_t entry_count_{};
    std::ofstream stream_{};
    bool completed_{};
};

SizeCandidateGroup::SizeCandidateGroup(
    const std::uint64_t size,
    std::vector<FileMetadata> in_memory_files,
    std::shared_ptr<SpilledGroupData> spilled_data,
    const std::uint64_t file_count)
    : size_(size),
      in_memory_files_(std::move(in_memory_files)),
      spilled_data_(std::move(spilled_data)),
      file_count_(file_count) {
}

std::uint64_t SizeCandidateGroup::size() const noexcept {
    return size_;
}

std::uint64_t SizeCandidateGroup::file_count() const noexcept {
    return file_count_;
}

bool SizeCandidateGroup::is_spilled() const noexcept {
    return static_cast<bool>(spilled_data_);
}

bool SizeCandidateGroup::ForEachFile(const CandidateCallback& on_file, GroupingError& error) const {
    error = {};
    if (!on_file) {
        SetError(error, GroupingErrorCode::InvalidOptions, Text(TextId::CoreGroupingCallbackRequired));
        return false;
    }

    if (!spilled_data_) {
        for (const FileMetadata& metadata : in_memory_files_) {
            if (!on_file(metadata)) {
                return false;
            }
        }
        return true;
    }

    std::ifstream stream(spilled_data_->path, std::ios::binary);
    if (!stream) {
        SetError(error, GroupingErrorCode::TemporaryStorageCorrupt, Text(TextId::CoreGroupingReopenFailed));
        return false;
    }

    std::uint32_t magic{};
    std::uint32_t version{};
    std::uint64_t stored_size{};
    std::uint64_t stored_count{};
    if (!ReadValue(stream, magic) ||
        !ReadValue(stream, version) ||
        !ReadValue(stream, stored_size) ||
        !ReadValue(stream, stored_count) ||
        magic != kSpoolMagic || version != kSpoolVersion || stored_size != size_ || stored_count != file_count_) {
        SetError(error, GroupingErrorCode::TemporaryStorageCorrupt, Text(TextId::CoreGroupingInvalidHeader));
        return false;
    }

    for (std::uint64_t index = 0; index != stored_count; ++index) {
        FileMetadata metadata{};
        if (!ReadMetadata(stream, metadata, error)) {
            return false;
        }
        if (metadata.size != size_) {
            SetError(error, GroupingErrorCode::TemporaryStorageCorrupt, Text(TextId::CoreGroupingMismatchedSize));
            return false;
        }
        if (!on_file(metadata)) {
            return false;
        }
    }
    return true;
}

SizeCandidateGroupBuilder::SizeCandidateGroupBuilder(GroupingOptions options)
    : options_(std::move(options)) {
}

SizeCandidateGroupBuilder::~SizeCandidateGroupBuilder() = default;

GroupingOutcome SizeCandidateGroupBuilder::Push(
    const FileMetadata& candidate,
    const SizeGroupCallback& on_group,
    GroupingStatistics& statistics,
    GroupingError& error) {
    error = {};
    if (!on_group || options_.max_in_memory_group_entries == 0U) {
        SetError(error, GroupingErrorCode::InvalidOptions, Text(TextId::CoreGroupingOptionsRequired));
        return GroupingOutcome::Failed;
    }
    if (statistics.received_candidate_count == std::numeric_limits<std::uint64_t>::max()) {
        SetError(error, GroupingErrorCode::InvalidOptions, Text(TextId::CoreGroupingCandidateCountOverflow));
        return GroupingOutcome::Failed;
    }
    ++statistics.received_candidate_count;

    if (!has_current_group_) {
        BeginGroup(candidate.size, statistics);
        const GroupingOutcome appended = AppendToCurrentGroup(candidate, statistics, error);
        if (appended == GroupingOutcome::Failed) {
            ResetCurrentGroup();
        }
        return appended;
    }

    if (candidate.size == current_size_) {
        const GroupingOutcome appended = AppendToCurrentGroup(candidate, statistics, error);
        if (appended == GroupingOutcome::Failed) {
            ResetCurrentGroup();
        }
        return appended;
    }

    if (!IsExpectedOrder(candidate.size)) {
        ResetCurrentGroup();
        SetError(error, GroupingErrorCode::InputOrderViolation, Text(TextId::CoreGroupingInputOrderViolation));
        return GroupingOutcome::Failed;
    }

    const GroupingOutcome completed_group = FinalizeCurrentGroup(on_group, statistics, error);
    if (completed_group != GroupingOutcome::Continue) {
        if (completed_group == GroupingOutcome::Failed) {
            ResetCurrentGroup();
        }
        return completed_group;
    }

    BeginGroup(candidate.size, statistics);
    const GroupingOutcome appended = AppendToCurrentGroup(candidate, statistics, error);
    if (appended == GroupingOutcome::Failed) {
        ResetCurrentGroup();
    }
    return appended;
}

GroupingOutcome SizeCandidateGroupBuilder::Finish(
    const SizeGroupCallback& on_group,
    GroupingStatistics& statistics,
    GroupingError& error) {
    error = {};
    if (!on_group || options_.max_in_memory_group_entries == 0U) {
        SetError(error, GroupingErrorCode::InvalidOptions, Text(TextId::CoreGroupingOptionsRequired));
        return GroupingOutcome::Failed;
    }
    if (!has_current_group_) {
        return GroupingOutcome::Continue;
    }
    return FinalizeCurrentGroup(on_group, statistics, error);
}

GroupingOutcome SizeCandidateGroupBuilder::AppendToCurrentGroup(
    const FileMetadata& candidate,
    GroupingStatistics& statistics,
    GroupingError& error) {
    if (current_group_entry_count_ == std::numeric_limits<std::uint64_t>::max()) {
        SetError(error, GroupingErrorCode::TemporaryStorageFailure, Text(TextId::CoreGroupingEntryCountOverflow));
        return GroupingOutcome::Failed;
    }

    if (spool_writer_) {
        if (!spool_writer_->Append(candidate, error)) {
            return GroupingOutcome::Failed;
        }
        ++statistics.spilled_entry_count;
    } else if (in_memory_files_.size() < options_.max_in_memory_group_entries) {
        in_memory_files_.push_back(candidate);
        statistics.max_in_memory_group_entry_count = std::max(
            statistics.max_in_memory_group_entry_count,
            static_cast<std::uint64_t>(in_memory_files_.size()));
    } else {
        if (!options_.temporary_storage) {
            SetError(error, GroupingErrorCode::TemporaryStorageUnavailable, Text(TextId::CoreGroupingNoTempStorage));
            return GroupingOutcome::Failed;
        }

        auto writer = std::make_unique<SpoolWriter>(
            options_.temporary_storage,
            options_.temporary_storage->AllocateSpoolPath(),
            current_size_,
            error);
        if (!writer->IsOpen()) {
            return GroupingOutcome::Failed;
        }
        for (const FileMetadata& buffered : in_memory_files_) {
            if (!writer->Append(buffered, error)) {
                return GroupingOutcome::Failed;
            }
            ++statistics.spilled_entry_count;
        }
        if (!writer->Append(candidate, error)) {
            return GroupingOutcome::Failed;
        }
        ++statistics.spilled_entry_count;
        ++statistics.spilled_group_count;
        in_memory_files_.clear();
        in_memory_files_.shrink_to_fit();
        spool_writer_ = std::move(writer);
    }

    ++current_group_entry_count_;
    statistics.largest_group_entry_count = std::max(
        statistics.largest_group_entry_count,
        current_group_entry_count_);
    return GroupingOutcome::Continue;
}

GroupingOutcome SizeCandidateGroupBuilder::FinalizeCurrentGroup(
    const SizeGroupCallback& on_group,
    GroupingStatistics& statistics,
    GroupingError& error) {
    if (current_group_entry_count_ < 2U) {
        ++statistics.discarded_singleton_count;
        ResetCurrentGroup();
        return GroupingOutcome::Continue;
    }

    std::shared_ptr<SpilledGroupData> spilled_data;
    if (spool_writer_) {
        spilled_data = spool_writer_->Finish(error);
        if (!spilled_data) {
            return GroupingOutcome::Failed;
        }
    }

    SizeCandidateGroup group(
        current_size_,
        std::move(in_memory_files_),
        std::move(spilled_data),
        current_group_entry_count_);

    ResetCurrentGroup();
    ++statistics.emitted_group_count;
    if (!on_group(group)) {
        statistics.callback_stopped = true;
        return GroupingOutcome::Stop;
    }
    return GroupingOutcome::Continue;
}

bool SizeCandidateGroupBuilder::IsExpectedOrder(const std::uint64_t next_size) const noexcept {
    return options_.scan_order == ScanOrder::SizeDescending
        ? next_size < current_size_
        : next_size > current_size_;
}

void SizeCandidateGroupBuilder::BeginGroup(const std::uint64_t size, GroupingStatistics& statistics) {
    has_current_group_ = true;
    current_size_ = size;
    current_group_entry_count_ = 0U;
    ++statistics.source_size_group_count;
}

void SizeCandidateGroupBuilder::ResetCurrentGroup() {
    spool_writer_.reset();
    in_memory_files_.clear();
    has_current_group_ = false;
    current_size_ = 0U;
    current_group_entry_count_ = 0U;
}

} // namespace everytwins
