#include "everytwins/candidate_scope.h"
#include "everytwins/byte_comparator.h"
#include "everytwins/cleanup_batch.h"
#include "everytwins/everything_client.h"
#include "everytwins/full_hasher.h"
#include "everytwins/localization.h"
#include "everytwins/physical_space.h"
#include "everytwins/recycle_bin_cleanup.h"
#include "everytwins/sample_hasher.h"
#include "everytwins/scan_session.h"
#include "everytwins/size_candidate_group.h"
#include "everytwins/storage_class.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {

class TestFailure final : public std::runtime_error {
public:
    explicit TestFailure(const std::string& message)
        : std::runtime_error(message) {
    }
};

void Require(const bool condition, const char* message) {
    if (!condition) {
        throw TestFailure(message);
    }
}

void RequireErrorCode(
    const everytwins::GroupingErrorCode actual,
    const everytwins::GroupingErrorCode expected,
    const char* message) {
    if (actual != expected) {
        throw TestFailure(message);
    }
}

everytwins::FileMetadata MakeCandidate(
    const std::uint64_t size,
    const wchar_t* path,
    const std::size_t query_sequence) {
    everytwins::FileMetadata candidate{};
    candidate.path = std::filesystem::path(path);
    candidate.size = size;
    candidate.modified_time = FILETIME{0x12345678U, 0x00000001U};
    candidate.attributes = FILE_ATTRIBUTE_ARCHIVE;
    candidate.query_sequence = query_sequence;
    return candidate;
}

struct ObservedGroup final {
    std::uint64_t size{};
    std::uint64_t file_count{};
    bool spilled{};
    std::vector<std::wstring> paths{};
};

ObservedGroup ObserveGroup(const everytwins::SizeCandidateGroup& group) {
    ObservedGroup observed{};
    observed.size = group.size();
    observed.file_count = group.file_count();
    observed.spilled = group.is_spilled();

    everytwins::GroupingError error{};
    const bool succeeded = group.ForEachFile(
        [&observed](const everytwins::FileMetadata& candidate) {
            observed.paths.push_back(candidate.path.native());
            return true;
        },
        error);
    Require(succeeded, "reading an emitted group failed");
    RequireErrorCode(error.code, everytwins::GroupingErrorCode::None, "reading an emitted group reported an error");
    return observed;
}

class TemporaryFixture final {
public:
    TemporaryFixture() {
        std::error_code error;
        const std::filesystem::path temporary_directory = std::filesystem::temp_directory_path(error);
        Require(!error, "the system temporary directory is unavailable");

        static std::atomic_uint64_t counter{};
        root_ = temporary_directory /
            (L"EveryTwins-test-" + std::to_wstring(::GetCurrentProcessId()) + L"-" +
             std::to_wstring(::GetTickCount64()) + L"-" +
             std::to_wstring(counter.fetch_add(1U, std::memory_order_relaxed)));
        const bool created = std::filesystem::create_directory(root_, error);
        Require(created && !error, "could not create a disposable test directory");
    }

    ~TemporaryFixture() {
        std::error_code ignored;
        std::filesystem::remove_all(root_, ignored);
    }

    TemporaryFixture(const TemporaryFixture&) = delete;
    TemporaryFixture& operator=(const TemporaryFixture&) = delete;

    [[nodiscard]] const std::filesystem::path& root() const noexcept {
        return root_;
    }

private:
    std::filesystem::path root_{};
};

class SessionEventCollector final {
public:
    void Record(const everytwins::ScanEvent& event) {
        {
            std::scoped_lock lock(mutex_);
            events_.push_back(event);
        }
        condition_.notify_all();
    }

    void WaitForState(const everytwins::ScanState expected, const char* message) {
        std::unique_lock lock(mutex_);
        const bool observed = condition_.wait_for(
            lock,
            std::chrono::seconds(5),
            [this, expected] {
                for (const everytwins::ScanEvent& event : events_) {
                    if (event.state == expected) {
                        return true;
                    }
                }
                return false;
            });
        Require(observed, message);
    }

    void WaitForKind(const everytwins::ScanEventKind expected, const char* message) {
        std::unique_lock lock(mutex_);
        const bool observed = condition_.wait_for(
            lock,
            std::chrono::seconds(5),
            [this, expected] {
                for (const everytwins::ScanEvent& event : events_) {
                    if (event.kind == expected) {
                        return true;
                    }
                }
                return false;
            });
        Require(observed, message);
    }

    [[nodiscard]] std::vector<everytwins::ScanEvent> Snapshot() const {
        std::scoped_lock lock(mutex_);
        return events_;
    }

private:
    mutable std::mutex mutex_{};
    std::condition_variable condition_{};
    std::vector<everytwins::ScanEvent> events_{};
};

class EnumerationGate final {
public:
    void ArriveAndWait(const std::stop_token stop_token) {
        std::unique_lock lock(mutex_);
        reached_ = true;
        condition_.notify_all();
        while (!released_ && !stop_token.stop_requested()) {
            condition_.wait_for(lock, std::chrono::milliseconds(10));
        }
    }

    void WaitUntilReached(const char* message) {
        std::unique_lock lock(mutex_);
        const bool reached = condition_.wait_for(lock, std::chrono::seconds(5), [this] {
            return reached_;
        });
        Require(reached, message);
    }

    void Release() {
        {
            std::scoped_lock lock(mutex_);
            released_ = true;
        }
        condition_.notify_all();
    }

private:
    std::mutex mutex_{};
    std::condition_variable condition_{};
    bool reached_{};
    bool released_{};
};

bool EmitFixtureCandidates(
    const std::vector<everytwins::FileMetadata>& candidates,
    const everytwins::CandidateCallback& on_candidate,
    const std::stop_token stop_token,
    everytwins::QueryStatistics& statistics) {
    statistics.native_result_count = static_cast<std::uint64_t>(candidates.size());
    statistics.file_result_count = static_cast<std::uint64_t>(candidates.size());
    for (const everytwins::FileMetadata& candidate : candidates) {
        if (stop_token.stop_requested()) {
            statistics.callback_stopped = true;
            return true;
        }
        if (!on_candidate(candidate)) {
            statistics.callback_stopped = true;
            return true;
        }
        ++statistics.emitted_candidate_count;
    }
    return true;
}

everytwins::ScanStatistics RunFixtureSession(
    everytwins::ScanOptions options,
    const std::vector<everytwins::FileMetadata>& candidates,
    SessionEventCollector& events) {
    everytwins::ScanSession session(
        std::move(options),
        [&events](const everytwins::ScanEvent& event) {
            events.Record(event);
        },
        [candidates](
            const everytwins::QueryOptions&,
            const everytwins::CandidateCallback& on_candidate,
            const std::stop_token stop_token,
            everytwins::QueryStatistics& statistics,
            everytwins::EverythingError&) {
            return EmitFixtureCandidates(candidates, on_candidate, stop_token, statistics);
        });
    Require(session.Start(), "fixture session did not start");
    events.WaitForKind(everytwins::ScanEventKind::Completed, "fixture session did not publish completion");
    Require(session.state() == everytwins::ScanState::Completed, "fixture session finished in the wrong state");
    return session.statistics();
}

bool ContainsState(
    const std::vector<everytwins::ScanEvent>& events,
    const everytwins::ScanState expected) {
    for (const everytwins::ScanEvent& event : events) {
        if (event.state == expected) {
            return true;
        }
    }
    return false;
}

bool ContainsKind(
    const std::vector<everytwins::ScanEvent>& events,
    const everytwins::ScanEventKind expected) {
    for (const everytwins::ScanEvent& event : events) {
        if (event.kind == expected) {
            return true;
        }
    }
    return false;
}

std::size_t CountState(
    const std::vector<everytwins::ScanEvent>& events,
    const everytwins::ScanState expected) {
    return static_cast<std::size_t>(std::count_if(
        events.begin(),
        events.end(),
        [expected](const everytwins::ScanEvent& event) { return event.state == expected; }));
}

std::size_t CountKind(
    const std::vector<everytwins::ScanEvent>& events,
    const everytwins::ScanEventKind expected) {
    return static_cast<std::size_t>(std::count_if(
        events.begin(),
        events.end(),
        [expected](const everytwins::ScanEvent& event) { return event.kind == expected; }));
}

std::size_t CountStateChanges(
    const std::vector<everytwins::ScanEvent>& events,
    const everytwins::ScanState expected) {
    return static_cast<std::size_t>(std::count_if(
        events.begin(),
        events.end(),
        [expected](const everytwins::ScanEvent& event) {
            return event.kind == everytwins::ScanEventKind::StateChanged && event.state == expected;
        }));
}

std::shared_ptr<const everytwins::DuplicateGroup> FirstDuplicateGroup(
    const std::vector<everytwins::ScanEvent>& events) {
    for (const everytwins::ScanEvent& event : events) {
        if (event.duplicate_group) {
            return event.duplicate_group;
        }
    }
    return {};
}

std::size_t CountDirectoryEntries(const std::filesystem::path& directory) {
    std::error_code error;
    std::size_t count{};
    std::filesystem::directory_iterator iterator(directory, error);
    const std::filesystem::directory_iterator end{};
    while (!error && iterator != end) {
        ++count;
        iterator.increment(error);
    }
    Require(!error, "could not inspect the disposable test directory");
    return count;
}

void WriteFixtureBytes(
    const std::filesystem::path& path,
    const std::vector<std::uint8_t>& bytes) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    Require(static_cast<bool>(stream), "could not create a disposable sample file");
    if (!bytes.empty()) {
        stream.write(
            reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    }
    Require(static_cast<bool>(stream), "could not write a disposable sample file");
}

void SetFixtureLastWriteTime(const std::filesystem::path& path, const FILETIME timestamp) {
    const HANDLE handle = ::CreateFileW(
        path.c_str(),
        FILE_WRITE_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    Require(handle != INVALID_HANDLE_VALUE, "could not open a disposable file to restore its timestamp");
    const BOOL succeeded = ::SetFileTime(handle, nullptr, nullptr, &timestamp);
    const DWORD error = succeeded == FALSE ? ::GetLastError() : ERROR_SUCCESS;
    ::CloseHandle(handle);
    Require(succeeded != FALSE, "could not restore a disposable file timestamp");
    Require(error == ERROR_SUCCESS, "restoring a disposable file timestamp returned an unexpected error");
}

everytwins::FileMetadata SnapshotFixtureCandidate(
    const std::filesystem::path& path,
    const std::size_t query_sequence) {
    WIN32_FILE_ATTRIBUTE_DATA attributes{};
    Require(
        ::GetFileAttributesExW(
            path.c_str(),
            GetFileExInfoStandard,
            &attributes) != FALSE,
        "could not snapshot a disposable candidate file");

    ULARGE_INTEGER file_size{};
    file_size.LowPart = attributes.nFileSizeLow;
    file_size.HighPart = attributes.nFileSizeHigh;

    everytwins::FileMetadata candidate{};
    candidate.path = path;
    candidate.size = file_size.QuadPart;
    candidate.modified_time = attributes.ftLastWriteTime;
    candidate.attributes = attributes.dwFileAttributes;
    candidate.query_sequence = query_sequence;
    return candidate;
}

std::vector<std::uint8_t> MakeFixtureBytes(const std::size_t size) {
    std::vector<std::uint8_t> bytes(size);
    for (std::size_t index = 0U; index < bytes.size(); ++index) {
        bytes[index] = static_cast<std::uint8_t>((index * 31U + index / 7U + 0x5aU) & 0xffU);
    }
    return bytes;
}

std::vector<std::uint8_t> MakeBlake3FixtureBytes(const std::size_t size) {
    std::vector<std::uint8_t> bytes(size);
    for (std::size_t index = 0U; index < bytes.size(); ++index) {
        bytes[index] = static_cast<std::uint8_t>(index % 251U);
    }
    return bytes;
}

void PushAndRequireContinue(
    everytwins::SizeCandidateGroupBuilder& builder,
    const everytwins::FileMetadata& candidate,
    const everytwins::SizeGroupCallback& on_group,
    everytwins::GroupingStatistics& statistics,
    everytwins::GroupingError& error) {
    const everytwins::GroupingOutcome outcome = builder.Push(candidate, on_group, statistics, error);
    Require(outcome == everytwins::GroupingOutcome::Continue, "unexpected grouping failure");
    RequireErrorCode(error.code, everytwins::GroupingErrorCode::None, "grouping reported an unexpected error");
}

void TestDescendingGrouping() {
    everytwins::GroupingOptions options{};
    options.max_in_memory_group_entries = 8U;
    everytwins::SizeCandidateGroupBuilder builder(options);
    everytwins::GroupingStatistics statistics{};
    everytwins::GroupingError error{};
    std::vector<ObservedGroup> groups;
    const auto on_group = [&groups](const everytwins::SizeCandidateGroup& group) {
        groups.push_back(ObserveGroup(group));
        return true;
    };

    const std::array<everytwins::FileMetadata, 5U> candidates = {{
        MakeCandidate(900U, L"D:\\fixture\\large-a.bin", 0U),
        MakeCandidate(900U, L"D:\\fixture\\large-b.bin", 1U),
        MakeCandidate(400U, L"D:\\fixture\\small-a.bin", 2U),
        MakeCandidate(400U, L"D:\\fixture\\small-b.bin", 3U),
        MakeCandidate(100U, L"D:\\fixture\\singleton.bin", 4U),
    }};
    for (const auto& candidate : candidates) {
        PushAndRequireContinue(builder, candidate, on_group, statistics, error);
    }

    Require(builder.Finish(on_group, statistics, error) == everytwins::GroupingOutcome::Continue, "descending finish failed");
    Require(groups.size() == 2U, "descending grouping emitted the wrong number of groups");
    Require(groups[0].size == 900U && groups[0].file_count == 2U, "descending first group is incorrect");
    Require(groups[1].size == 400U && groups[1].file_count == 2U, "descending second group is incorrect");
    Require(!groups[0].spilled && !groups[1].spilled, "ordinary groups were unexpectedly spooled");
    Require(statistics.received_candidate_count == 5U, "descending received count is incorrect");
    Require(statistics.source_size_group_count == 3U, "descending source group count is incorrect");
    Require(statistics.emitted_group_count == 2U, "descending emitted count is incorrect");
    Require(statistics.discarded_singleton_count == 1U, "descending singleton count is incorrect");
    Require(statistics.largest_group_entry_count == 2U, "descending largest group count is incorrect");
    Require(statistics.max_in_memory_group_entry_count == 2U, "descending in-memory maximum is incorrect");
}

void TestAscendingGrouping() {
    everytwins::GroupingOptions options{};
    options.scan_order = everytwins::ScanOrder::SizeAscending;
    options.max_in_memory_group_entries = 8U;
    everytwins::SizeCandidateGroupBuilder builder(options);
    everytwins::GroupingStatistics statistics{};
    everytwins::GroupingError error{};
    std::vector<ObservedGroup> groups;
    const auto on_group = [&groups](const everytwins::SizeCandidateGroup& group) {
        groups.push_back(ObserveGroup(group));
        return true;
    };

    const std::array<everytwins::FileMetadata, 6U> candidates = {{
        MakeCandidate(100U, L"D:\\fixture\\a-1.bin", 0U),
        MakeCandidate(100U, L"D:\\fixture\\a-2.bin", 1U),
        MakeCandidate(400U, L"D:\\fixture\\b-1.bin", 2U),
        MakeCandidate(400U, L"D:\\fixture\\b-2.bin", 3U),
        MakeCandidate(900U, L"D:\\fixture\\c-1.bin", 4U),
        MakeCandidate(900U, L"D:\\fixture\\c-2.bin", 5U),
    }};
    for (const auto& candidate : candidates) {
        PushAndRequireContinue(builder, candidate, on_group, statistics, error);
    }

    Require(builder.Finish(on_group, statistics, error) == everytwins::GroupingOutcome::Continue, "ascending finish failed");
    Require(groups.size() == 3U, "ascending grouping emitted the wrong number of groups");
    Require(groups[0].size == 100U && groups[1].size == 400U && groups[2].size == 900U, "ascending group order is incorrect");
    Require(statistics.discarded_singleton_count == 0U, "ascending discarded a non-singleton group");
}

void TestInputOrderViolation() {
    everytwins::GroupingOptions options{};
    everytwins::SizeCandidateGroupBuilder builder(options);
    everytwins::GroupingStatistics statistics{};
    everytwins::GroupingError error{};
    std::size_t emitted_groups{};
    const auto on_group = [&emitted_groups](const everytwins::SizeCandidateGroup&) {
        ++emitted_groups;
        return true;
    };

    PushAndRequireContinue(builder, MakeCandidate(900U, L"D:\\fixture\\first.bin", 0U), on_group, statistics, error);
    PushAndRequireContinue(builder, MakeCandidate(900U, L"D:\\fixture\\first-copy.bin", 1U), on_group, statistics, error);
    PushAndRequireContinue(builder, MakeCandidate(400U, L"D:\\fixture\\second.bin", 2U), on_group, statistics, error);
    const everytwins::GroupingOutcome outcome = builder.Push(
        MakeCandidate(500U, L"D:\\fixture\\out-of-order.bin", 3U),
        on_group,
        statistics,
        error);
    Require(outcome == everytwins::GroupingOutcome::Failed, "out-of-order input was accepted");
    RequireErrorCode(error.code, everytwins::GroupingErrorCode::InputOrderViolation, "wrong error for out-of-order input");
    Require(emitted_groups == 1U, "out-of-order input emitted an invalid extra group");
}

void TestSpilledGroupAndCleanup() {
    TemporaryFixture fixture;
    everytwins::GroupingError storage_error{};
    auto storage = everytwins::SessionTemporaryStorage::Create(fixture.root(), storage_error);
    Require(storage != nullptr, "could not create session temporary storage");
    RequireErrorCode(storage_error.code, everytwins::GroupingErrorCode::None, "storage creation reported an error");
    const std::filesystem::path session_directory = storage->directory();
    Require(std::filesystem::exists(session_directory), "session storage directory was not created");

    {
        everytwins::GroupingOptions options{};
        options.max_in_memory_group_entries = 2U;
        options.temporary_storage = storage;
        everytwins::SizeCandidateGroupBuilder builder(options);
        everytwins::GroupingStatistics statistics{};
        everytwins::GroupingError error{};
        std::vector<ObservedGroup> groups;
        std::size_t entries_during_callback{};
        const auto on_group = [&](const everytwins::SizeCandidateGroup& group) {
            groups.push_back(ObserveGroup(group));
            entries_during_callback = CountDirectoryEntries(session_directory);
            return true;
        };

        for (std::size_t index = 0U; index < 5U; ++index) {
            const std::wstring path = L"D:\\fixture\\spooled-" + std::to_wstring(index) + L".bin";
            PushAndRequireContinue(
                builder,
                MakeCandidate(777U, path.c_str(), index),
                on_group,
                statistics,
                error);
        }

        Require(builder.Finish(on_group, statistics, error) == everytwins::GroupingOutcome::Continue, "spilled group finish failed");
        Require(groups.size() == 1U, "spilled grouping emitted the wrong number of groups");
        Require(groups[0].spilled, "oversized group was not spooled");
        Require(groups[0].file_count == 5U && groups[0].paths.size() == 5U, "spooled group count is incorrect");
        Require(groups[0].paths[0].ends_with(L"spooled-0.bin"), "spooled metadata order changed");
        Require(groups[0].paths[4].ends_with(L"spooled-4.bin"), "spooled metadata tail is incorrect");
        Require(entries_during_callback == 1U, "spool file was not present while the group was being read");
        Require(CountDirectoryEntries(session_directory) == 0U, "spool file was not removed after the group callback");
        Require(statistics.spilled_group_count == 1U, "spilled group statistic is incorrect");
        Require(statistics.spilled_entry_count == 5U, "spilled entry statistic is incorrect");
        Require(statistics.max_in_memory_group_entry_count == 2U, "spilled in-memory maximum is incorrect");
    }

    storage.reset();
    Require(!std::filesystem::exists(session_directory), "session directory was not cleaned up");
}

void TestSpillRequiresTemporaryStorage() {
    everytwins::GroupingOptions options{};
    options.max_in_memory_group_entries = 1U;
    everytwins::SizeCandidateGroupBuilder builder(options);
    everytwins::GroupingStatistics statistics{};
    everytwins::GroupingError error{};
    const auto on_group = [](const everytwins::SizeCandidateGroup&) { return true; };

    PushAndRequireContinue(builder, MakeCandidate(300U, L"D:\\fixture\\one.bin", 0U), on_group, statistics, error);
    const everytwins::GroupingOutcome outcome = builder.Push(
        MakeCandidate(300U, L"D:\\fixture\\two.bin", 1U),
        on_group,
        statistics,
        error);
    Require(outcome == everytwins::GroupingOutcome::Failed, "oversized group without storage was accepted");
    RequireErrorCode(
        error.code,
        everytwins::GroupingErrorCode::TemporaryStorageUnavailable,
        "wrong error for missing temporary storage");
}

void TestCandidateScopeBoundaries() {
    everytwins::QueryOptions options{};
    options.include_paths.emplace_back(L"D:/Photo/");
    options.exclude_paths.emplace_back(L"D:/Photo/Cache/");
    const everytwins::CandidateScope scope(options);

    Require(scope.IsInScope(std::filesystem::path(L"d:\\photo\\Album\\image.jpg")), "case-insensitive include failed");
    Require(scope.IsInScope(std::filesystem::path(L"D:\\Photo\\Cache2\\image.jpg")), "path-component boundary was too broad");
    Require(!scope.IsInScope(std::filesystem::path(L"D:\\Photos\\image.jpg")), "D:\\Photo matched D:\\Photos");
    Require(!scope.IsInScope(std::filesystem::path(L"D:\\Photo\\Cache\\image.jpg")), "exclude path was not applied");
    Require(!scope.IsInScope(std::filesystem::path(L"E:\\Photo\\image.jpg")), "outside include root was accepted");
}

void TestEverythingSearchExpressionSort() {
    everytwins::QueryOptions descending{};
    descending.minimum_size_bytes = 123U;
    const std::wstring descending_expression = everytwins::EverythingClient::BuildSearchExpression(descending);
    Require(
        descending_expression.find(L"dupe:size-descending") != std::wstring::npos,
        "descending search did not encode the Everything duplicate-size sort direction");
    Require(
        descending_expression.find(L"dupe:size-ascending") == std::wstring::npos,
        "descending search encoded the ascending duplicate-size sort direction");

    everytwins::QueryOptions ascending = descending;
    ascending.scan_order = everytwins::ScanOrder::SizeAscending;
    const std::wstring ascending_expression = everytwins::EverythingClient::BuildSearchExpression(ascending);
    Require(
        ascending_expression.find(L"dupe:size-ascending") != std::wstring::npos,
        "ascending search did not encode the Everything duplicate-size sort direction");
    Require(
        ascending_expression.find(L"dupe:size-descending") == std::wstring::npos,
        "ascending search encoded the descending duplicate-size sort direction");
}

void TestConnectionFailure() {
    everytwins::EverythingConnectionOptions options{};
    options.instance_names.push_back(
        L"EveryTwins-test-missing-instance-" +
        std::to_wstring(::GetCurrentProcessId()) + L"-" +
        std::to_wstring(::GetTickCount64()));

    everytwins::EverythingClient client;
    everytwins::EverythingCapabilities capabilities{};
    everytwins::EverythingError error{};
    Require(!client.Connect(capabilities, error, options), "a nonexistent Everything instance connected");
    Require(error.code == everytwins::EverythingErrorCode::IpcUnavailable, "wrong error code for connection failure");
    Require(!error.message.empty(), "connection failure did not provide an actionable message");
}

void TestInvalidCandidateCallback() {
    everytwins::EverythingClient client;
    everytwins::QueryStatistics statistics{};
    everytwins::EverythingError error{};
    const everytwins::QueryOptions options{};
    Require(
        !client.EnumerateSizeDuplicateCandidates(options, {}, statistics, error),
        "an empty candidate callback was accepted");
    Require(error.code == everytwins::EverythingErrorCode::InvalidOptions, "wrong error for an empty candidate callback");
}

void TestSampleFingerprintWindowsAndIdentity() {
    TemporaryFixture fixture;
    constexpr std::size_t file_size = 512U * 1024U;
    std::vector<std::uint8_t> base = MakeFixtureBytes(file_size);
    std::vector<std::uint8_t> same = base;
    std::vector<std::uint8_t> difference_outside_sample = base;
    std::vector<std::uint8_t> difference_inside_sample = base;
    difference_outside_sample[70000U] ^= 0xffU;
    difference_inside_sample[150000U] ^= 0xffU;

    const auto first_path = fixture.root() / L"sample-a.bin";
    const auto second_path = fixture.root() / L"sample-b.bin";
    const auto outside_path = fixture.root() / L"sample-different-outside-window.bin";
    const auto inside_path = fixture.root() / L"sample-different-inside-window.bin";
    WriteFixtureBytes(first_path, base);
    WriteFixtureBytes(second_path, same);
    WriteFixtureBytes(outside_path, difference_outside_sample);
    WriteFixtureBytes(inside_path, difference_inside_sample);

    everytwins::SampleHashOptions options{};
    options.full_read_threshold_override = 320U * 1024U;
    const everytwins::SampleHasher hasher(options);
    const everytwins::SampleHashResult first = hasher.Hash(first_path, file_size);
    const everytwins::SampleHashResult second = hasher.Hash(second_path, file_size);
    const everytwins::SampleHashResult outside = hasher.Hash(outside_path, file_size);
    const everytwins::SampleHashResult inside = hasher.Hash(inside_path, file_size);

    Require(first.Succeeded() && second.Succeeded() && outside.Succeeded() && inside.Succeeded(), "sample hashing fixture failed");
    Require(first.coverage == everytwins::HashCoverage::Sampled, "large fixture was not marked as sampled");
    Require(first.bytes_read == 5U * 64U * 1024U, "large-file sample read size is incorrect");
    Require(first.fingerprint == second.fingerprint, "identical files produced different sample fingerprints");
    Require(first.fingerprint == outside.fingerprint, "an unsampled byte changed the sample fingerprint");
    Require(first.fingerprint != inside.fingerprint, "a sampled byte did not change the sample fingerprint");
    Require(first.initial_identity.IsSameFileVersion(first.final_identity), "unchanged file identity did not remain stable");
    Require(first.fingerprint.ToHex().size() == 64U, "sample fingerprint hex length is incorrect");
}

void TestSampleStaleCandidateAndCancellation() {
    TemporaryFixture fixture;
    const auto path = fixture.root() / L"stale-sample.bin";
    const std::vector<std::uint8_t> bytes = MakeFixtureBytes(1024U);
    WriteFixtureBytes(path, bytes);

    const everytwins::SampleHasher hasher;
    const everytwins::SampleHashResult stale = hasher.Hash(path, bytes.size() - 1U);
    Require(stale.status == everytwins::SampleHashStatus::ChangedDuringScan, "stale candidate size was accepted");

    everytwins::FileMetadata stale_metadata{};
    stale_metadata.path = path;
    stale_metadata.size = bytes.size();
    stale_metadata.modified_time = FILETIME{};
    const everytwins::SampleHashResult stale_timestamp = hasher.Hash(stale_metadata);
    Require(stale_timestamp.status == everytwins::SampleHashStatus::ChangedDuringScan, "stale candidate timestamp was accepted");

    std::stop_source stop_source;
    stop_source.request_stop();
    const everytwins::SampleHashResult cancelled = hasher.Hash(path, bytes.size(), stop_source.get_token());
    Require(cancelled.status == everytwins::SampleHashStatus::Cancelled, "cancelled sample hashing was not stopped");

    const auto missing_path = fixture.root() / L"missing-sample.bin";
    const everytwins::SampleHashResult missing = hasher.Hash(missing_path, 0U);
    Require(missing.status == everytwins::SampleHashStatus::Unavailable, "missing sample file was not classified as unavailable");
}

void TestSmallFileFullCoverageAndStorageThresholds() {
    TemporaryFixture fixture;
    constexpr std::size_t file_size = 1024U;
    const auto path = fixture.root() / L"small-full-coverage.bin";
    WriteFixtureBytes(path, MakeFixtureBytes(file_size));

    const everytwins::SampleHashResult sample = everytwins::SampleHasher().Hash(path, file_size);
    const everytwins::FullHashResult full = everytwins::FullFileHasher().Hash(path, file_size);
    Require(sample.Succeeded() && full.Succeeded(), "small full-coverage fixture failed");
    Require(sample.coverage == everytwins::HashCoverage::Full, "small file was not marked as full coverage");
    Require(sample.bytes_read == file_size, "small file was not read exactly once by the first stage");
    Require(sample.fingerprint.bytes == full.fingerprint.bytes, "full-coverage fingerprint cannot be reused as a full BLAKE3 digest");
    Require(
        everytwins::StorageClassifier::FullReadThreshold(everytwins::StorageClass::LocalNoSeekPenalty) == 4ULL * 1024ULL * 1024ULL,
        "SSD threshold is incorrect");
    Require(
        everytwins::StorageClassifier::FullReadThreshold(everytwins::StorageClass::LocalSeekPenalty) == 32ULL * 1024ULL * 1024ULL,
        "HDD threshold is incorrect");
    Require(
        everytwins::StorageClassifier::FullReadThreshold(everytwins::StorageClass::Network) == 64ULL * 1024ULL * 1024ULL,
        "network threshold is incorrect");
    Require(
        everytwins::StorageClassifier::FullReadThreshold(everytwins::StorageClass::Unknown) == 32ULL * 1024ULL * 1024ULL,
        "unknown-device threshold is incorrect");
}

void TestFullBlake3VectorsAndIdentity() {
    TemporaryFixture fixture;
    const everytwins::FullFileHasher hasher;

    const auto check_vector = [&](
        const std::size_t size,
        const wchar_t* name,
        const wchar_t* expected_hash) {
        const auto path = fixture.root() / name;
        WriteFixtureBytes(path, MakeBlake3FixtureBytes(size));
        const everytwins::FullHashResult result = hasher.Hash(path, size);
        Require(result.Succeeded(), "BLAKE3 test vector hashing failed");
        Require(result.bytes_read == size, "full hash read byte count is incorrect");
        Require(result.fingerprint.ToHex() == expected_hash, "BLAKE3 test vector did not match the official digest");
        Require(result.initial_identity.IsSameFileVersion(result.final_identity), "full hash identity did not remain stable");
    };

    check_vector(
        0U,
        L"blake3-empty.bin",
        L"af1349b9f5f9a1a6a0404dea36dcc9499bcb25c9adc112b7cc9a93cae41f3262");
    check_vector(
        1024U,
        L"blake3-1024.bin",
        L"42214739f095a406f3fc83deb889744ac00df831c10daa55189b5d121c855af7");
    check_vector(
        1025U,
        L"blake3-1025.bin",
        L"d00278ae47eb27b34faecf67b4fe263f82d5412916c1ffd97c8cb7fb814b8444");
    check_vector(
        2048U,
        L"blake3-2048.bin",
        L"e776b6028c7cd22a4d0ba182a8bf62205d2ef576467e838ed6f2529b85fba24a");
    check_vector(
        4097U,
        L"blake3-4097.bin",
        L"9b4052b38f1c5fc8b1f9ff7ac7b27cd242487b3d890d15c96a1c25b8aa0fb995");
}

void TestFullHashCancellationAndStaleCandidate() {
    TemporaryFixture fixture;
    constexpr std::size_t file_size = 2U * 1024U * 1024U + 333U;
    const auto path = fixture.root() / L"full-hash-control.bin";
    WriteFixtureBytes(path, MakeFixtureBytes(file_size));

    everytwins::FullHashOptions options{};
    options.read_buffer_bytes = 64U * 1024U;
    const everytwins::FullFileHasher hasher(options);
    std::uint64_t progress_calls{};
    const everytwins::FullHashResult completed = hasher.Hash(
        path,
        file_size,
        {},
        [&progress_calls](const std::uint64_t bytes_read, const std::uint64_t total_bytes) {
            ++progress_calls;
            return bytes_read <= total_bytes;
        });
    Require(completed.Succeeded(), "full hash control fixture failed");
    Require(progress_calls > 1U, "full hash progress callback was not incremental");

    std::stop_source stop_source;
    stop_source.request_stop();
    const everytwins::FullHashResult cancelled = hasher.Hash(path, file_size, stop_source.get_token());
    Require(cancelled.status == everytwins::FullHashStatus::Cancelled, "cancelled full hashing was not stopped");

    const everytwins::FullHashResult callback_cancelled = hasher.Hash(
        path,
        file_size,
        {},
        [](const std::uint64_t bytes_read, const std::uint64_t) { return bytes_read == 0U; });
    Require(callback_cancelled.status == everytwins::FullHashStatus::Cancelled, "progress callback did not stop full hashing");
    Require(callback_cancelled.bytes_read == options.read_buffer_bytes, "callback cancellation did not stop after one read");

    const everytwins::FullHashResult stale_size = hasher.Hash(path, file_size - 1U);
    Require(stale_size.status == everytwins::FullHashStatus::ChangedDuringScan, "stale full-hash size was accepted");

    everytwins::FileMetadata stale_metadata{};
    stale_metadata.path = path;
    stale_metadata.size = file_size;
    stale_metadata.modified_time = FILETIME{};
    const everytwins::FullHashResult stale_timestamp = hasher.Hash(stale_metadata);
    Require(stale_timestamp.status == everytwins::FullHashStatus::ChangedDuringScan, "stale full-hash timestamp was accepted");

    const auto missing_path = fixture.root() / L"missing-full-hash.bin";
    const everytwins::FullHashResult missing = hasher.Hash(missing_path, 0U);
    Require(missing.status == everytwins::FullHashStatus::Unavailable, "missing full-hash file was not classified as unavailable");
}

void TestByteComparisonAndIdentity() {
    TemporaryFixture fixture;
    constexpr std::size_t file_size = 128U * 1024U + 37U;
    const auto first_path = fixture.root() / L"byte-compare-first.bin";
    const auto equal_path = fixture.root() / L"byte-compare-equal.bin";
    const auto different_path = fixture.root() / L"byte-compare-different.bin";
    const std::vector<std::uint8_t> bytes = MakeFixtureBytes(file_size);
    std::vector<std::uint8_t> different_bytes = bytes;
    different_bytes[file_size / 2U] ^= 0x7fU;
    WriteFixtureBytes(first_path, bytes);
    WriteFixtureBytes(equal_path, bytes);
    WriteFixtureBytes(different_path, different_bytes);

    everytwins::FullHashOptions hash_options{};
    hash_options.read_buffer_bytes = 16U * 1024U;
    const everytwins::FullFileHasher hasher(hash_options);
    const everytwins::FullHashResult first_hash = hasher.Hash(first_path, file_size);
    const everytwins::FullHashResult equal_hash = hasher.Hash(equal_path, file_size);
    const everytwins::FullHashResult different_hash = hasher.Hash(different_path, file_size);
    Require(
        first_hash.Succeeded() && equal_hash.Succeeded() && different_hash.Succeeded(),
        "byte-comparison fixture full hashes failed");

    everytwins::FileMetadata first{};
    first.path = first_path;
    first.size = file_size;
    first.modified_time = first_hash.final_identity.modified_time;
    everytwins::FileMetadata equal{};
    equal.path = equal_path;
    equal.size = file_size;
    equal.modified_time = equal_hash.final_identity.modified_time;
    everytwins::FileMetadata different{};
    different.path = different_path;
    different.size = file_size;
    different.modified_time = different_hash.final_identity.modified_time;

    everytwins::ByteComparisonOptions comparison_options{};
    comparison_options.read_buffer_bytes = 16U * 1024U;
    const everytwins::ByteComparator comparator(comparison_options);
    std::uint64_t progress_calls{};
    const everytwins::ByteComparisonResult matched = comparator.Compare(
        first,
        first_hash.final_identity,
        equal,
        equal_hash.final_identity,
        {},
        [&progress_calls](const std::uint64_t bytes_compared, const std::uint64_t total_bytes) {
            ++progress_calls;
            return bytes_compared <= total_bytes;
        });
    Require(matched.Succeeded() && matched.contents_equal, "identical files did not byte-compare equal");
    Require(matched.bytes_compared == file_size, "matching comparison did not read the complete file");
    Require(progress_calls > 1U, "byte-comparison progress was not incremental");
    Require(
        matched.first_initial_identity.IsSameFileVersion(matched.first_final_identity) &&
            matched.second_initial_identity.IsSameFileVersion(matched.second_final_identity),
        "byte-comparison identities did not remain stable");

    const everytwins::ByteComparisonResult direct_matched = comparator.Compare(first, equal);
    Require(
        direct_matched.Succeeded() && direct_matched.contents_equal,
        "direct byte comparison did not accept matching metadata snapshots");

    const everytwins::ByteComparisonResult mismatch = comparator.Compare(
        first,
        first_hash.final_identity,
        different,
        different_hash.final_identity);
    Require(mismatch.Succeeded() && !mismatch.contents_equal, "different files were accepted as byte-equal");
    Require(mismatch.bytes_compared > 0U, "mismatching comparison did not inspect any bytes");

    std::stop_source stop_source;
    stop_source.request_stop();
    const everytwins::ByteComparisonResult cancelled = comparator.Compare(
        first,
        first_hash.final_identity,
        equal,
        equal_hash.final_identity,
        stop_source.get_token());
    Require(
        cancelled.status == everytwins::ByteComparisonStatus::Cancelled,
        "cancelled byte comparison was not stopped");

    std::vector<std::uint8_t> changed_equal_bytes = bytes;
    changed_equal_bytes[17U] ^= 0x31U;
    WriteFixtureBytes(equal_path, changed_equal_bytes);
    const everytwins::ByteComparisonResult stale = comparator.Compare(
        first,
        first_hash.final_identity,
        equal,
        equal_hash.final_identity);
    Require(
        stale.status == everytwins::ByteComparisonStatus::ChangedDuringScan,
        "byte comparison accepted a candidate changed after full hashing");
}

void TestRecycleBinPreflightAndAudit() {
    TemporaryFixture fixture;
    const std::filesystem::path target_path = fixture.root() / L"cleanup-target.bin";
    const std::filesystem::path retained_path = fixture.root() / L"cleanup-retained.bin";
    const std::vector<std::uint8_t> bytes = MakeFixtureBytes(128U * 1024U + 19U);
    WriteFixtureBytes(target_path, bytes);
    WriteFixtureBytes(retained_path, bytes);

    const everytwins::FileMetadata target = SnapshotFixtureCandidate(target_path, 0U);
    const everytwins::FileMetadata retained = SnapshotFixtureCandidate(retained_path, 1U);
    const everytwins::FullHashResult target_hash = everytwins::FullFileHasher().Hash(target);
    const everytwins::FullHashResult retained_hash = everytwins::FullFileHasher().Hash(retained);
    Require(target_hash.Succeeded() && retained_hash.Succeeded(), "cleanup fixture could not obtain confirmed identities");

    everytwins::DuplicateGroup full_group{};
    full_group.file_size = target.size;
    full_group.full_hash = target_hash.fingerprint;
    full_group.verification = everytwins::DuplicateVerification::FullBlake3;
    full_group.files = {target, retained};
    full_group.verified_identities = {target_hash.final_identity, retained_hash.final_identity};
    const auto full_item = everytwins::MakeRecycleBinCleanupItem(full_group, 0U, 1U);
    Require(full_item.has_value(), "could not construct a full-hash cleanup request");

    const everytwins::RecycleBinCleanupResult ready = everytwins::PreflightRecycleBinCleanup(*full_item);
    Require(ready.ReadyForRecycle(), "full-hash cleanup preflight rejected an unchanged disposable file");

    everytwins::DuplicateGroup metadata_group{};
    metadata_group.file_size = target.size;
    metadata_group.verification = everytwins::DuplicateVerification::SameSizeCandidate;
    metadata_group.files = {target, retained};
    const auto user_selected_item = everytwins::MakeUserSelectedRecycleBinCleanupItem(metadata_group, 0U, 1U);
    Require(user_selected_item.has_value() && user_selected_item->user_confirmed_candidate,
            "could not construct a user-confirmed metadata cleanup request");
    const everytwins::RecycleBinCleanupResult user_selected_ready =
        everytwins::PreflightRecycleBinCleanup(*user_selected_item);
    Require(user_selected_ready.ReadyForRecycle(),
            "user-confirmed metadata candidate preflight rejected unchanged disposable files");
    metadata_group.verification = everytwins::DuplicateVerification::SampleHashCandidate;
    const auto user_selected_sample_item =
        everytwins::MakeUserSelectedRecycleBinCleanupItem(metadata_group, 0U, 1U);
    Require(user_selected_sample_item.has_value() && user_selected_sample_item->user_confirmed_candidate,
            "could not construct a user-confirmed sampled cleanup request");
    Require(
        everytwins::PreflightRecycleBinCleanup(*user_selected_sample_item).ReadyForRecycle(),
        "user-confirmed sampled candidate preflight rejected unchanged disposable files");

    everytwins::RecycleBinAuditRecord audit_record{};
    audit_record.recorded_at = std::chrono::system_clock::now();
    audit_record.context.session_id = L"fixture-session";
    audit_record.context.verified_at = audit_record.recorded_at;
    audit_record.context.selected_estimated_reclaim_before_bytes = target.size;
    audit_record.item = *full_item;
    audit_record.result = ready;
    std::wstring audit_error;
    const std::filesystem::path audit_path = fixture.root() / L"audit" / L"recycle-bin.jsonl";
    Require(
        everytwins::AppendRecycleBinAuditRecord(audit_path, audit_record, audit_error),
        "could not write a disposable recycle audit record");
    std::ifstream audit_stream(audit_path, std::ios::binary);
    const std::string audit_json{
        std::istreambuf_iterator<char>(audit_stream),
        std::istreambuf_iterator<char>()};
    Require(audit_json.find("EveryTwins.RecycleAudit.v1") != std::string::npos, "recycle audit schema is missing");
    Require(audit_json.find("ready-for-recycle") != std::string::npos, "recycle audit outcome is missing");
    Require(audit_json.find("fixture-session") != std::string::npos, "recycle audit session id is missing");

    everytwins::RecycleBinAuditRecord user_selected_audit{};
    user_selected_audit.recorded_at = std::chrono::system_clock::now();
    user_selected_audit.context.session_id = L"fixture-user-selected";
    user_selected_audit.item = *user_selected_item;
    user_selected_audit.result = user_selected_ready;
    Require(
        everytwins::AppendRecycleBinAuditRecord(audit_path, user_selected_audit, audit_error),
        "could not write a user-confirmed candidate audit record");
    std::ifstream user_selected_audit_stream(audit_path, std::ios::binary);
    const std::string user_selected_audit_json{
        std::istreambuf_iterator<char>(user_selected_audit_stream),
        std::istreambuf_iterator<char>()};
    Require(user_selected_audit_json.find("\"userConfirmedCandidate\":true") != std::string::npos,
            "recycle audit did not mark a user-confirmed candidate");

    std::vector<std::uint8_t> changed = bytes;
    changed.push_back(0x7fU);
    WriteFixtureBytes(target_path, changed);
    const everytwins::RecycleBinCleanupResult stale = everytwins::PreflightRecycleBinCleanup(*full_item);
    Require(
        stale.status == everytwins::RecycleBinCleanupStatus::ChangedSinceVerification,
        "cleanup preflight accepted a file that changed after verification");

    WriteFixtureBytes(target_path, bytes);
    const everytwins::FileMetadata byte_target = SnapshotFixtureCandidate(target_path, 0U);
    const everytwins::FullHashResult byte_target_hash = everytwins::FullFileHasher().Hash(byte_target);
    Require(byte_target_hash.Succeeded(), "could not refresh the disposable byte-comparison target");
    everytwins::DuplicateGroup byte_group{};
    byte_group.file_size = byte_target.size;
    byte_group.verification = everytwins::DuplicateVerification::ByteForByte;
    byte_group.files = {byte_target, retained};
    byte_group.verified_identities = {byte_target_hash.final_identity, retained_hash.final_identity};
    const auto byte_item = everytwins::MakeRecycleBinCleanupItem(byte_group, 0U, 1U);
    Require(byte_item.has_value(), "could not construct a byte-for-byte cleanup request");
    Require(
        everytwins::PreflightRecycleBinCleanup(*byte_item).ReadyForRecycle(),
        "byte-for-byte cleanup preflight rejected matching disposable files");

    std::vector<std::uint8_t> same_size_changed = bytes;
    same_size_changed[same_size_changed.size() / 2U] ^= 0x3dU;
    WriteFixtureBytes(target_path, same_size_changed);
    SetFixtureLastWriteTime(target_path, byte_target.modified_time);
    const everytwins::RecycleBinCleanupResult strict_mismatch =
        everytwins::PreflightRecycleBinCleanup(*byte_item);
    Require(
        strict_mismatch.status == everytwins::RecycleBinCleanupStatus::ContentMismatch,
        "byte-for-byte cleanup preflight accepted a same-identity content mismatch");

    Require(
        !everytwins::MakeRecycleBinCleanupItem(metadata_group, 0U, 1U).has_value(),
        "unconfirmed group unexpectedly produced a content-confirmed cleanup request");
}

void TestPhysicalSpaceHardLinkAccounting() {
    everytwins::DuplicateGroup group{};
    group.verification = everytwins::DuplicateVerification::FullBlake3;
    group.files = {
        MakeCandidate(4096U, L"C:\\fixture-hard-link-a.bin", 0U),
        MakeCandidate(4096U, L"C:\\fixture-hard-link-b.bin", 1U),
        MakeCandidate(4096U, L"C:\\fixture-independent.bin", 2U),
    };
    everytwins::FileIdentity hard_link{};
    hard_link.volume_serial = 0x1001U;
    hard_link.file_id[0] = 1U;
    hard_link.link_count = 3U; // One link is deliberately outside this group.
    hard_link.allocation_size = 4096U;
    everytwins::FileIdentity independent{};
    independent.volume_serial = 0x1001U;
    independent.file_id[0] = 2U;
    independent.link_count = 1U;
    independent.allocation_size = 8192U;
    group.verified_identities = {hard_link, hard_link, independent};

    const everytwins::PhysicalSpaceEstimate maximum = everytwins::EstimateMaximumReclaimableSpace(group);
    Require(maximum.complete, "physical-space estimate rejected confirmed identities");
    Require(maximum.distinct_physical_file_count == 2U, "hard links were counted as separate physical files");
    Require(maximum.allocated_bytes == 12288U, "physical allocation total is incorrect");
    Require(maximum.reclaimable_bytes == 8192U, "maximum reclaim included a physical file with an external hard link");
    Require(
        maximum.reclaimable_bytes_by_volume.at(0x1001U) == 8192U,
        "maximum reclaim was not attributed to its physical volume");

    const everytwins::PhysicalSpaceEstimate hard_link_selection =
        everytwins::EstimateSelectedReclaimableSpace(group, {0U, 1U});
    Require(hard_link_selection.complete, "hard-link selection estimate is incomplete");
    Require(hard_link_selection.reclaimable_bytes == 0U, "partial hard-link removal was counted as reclaimable");

    const everytwins::PhysicalSpaceEstimate independent_selection =
        everytwins::EstimateSelectedReclaimableSpace(group, {2U});
    Require(independent_selection.complete, "independent selection estimate is incomplete");
    Require(independent_selection.reclaimable_bytes == 8192U, "last-link removal was not counted as reclaimable");

    const everytwins::PhysicalSpaceTransition transition =
        everytwins::EstimateSelectedReclaimableTransition(group, {0U, 1U, 2U}, 2U);
    Require(transition.before.complete && transition.after.complete, "physical transition estimate is incomplete");
    Require(transition.before.reclaimable_bytes == 8192U, "physical transition before estimate is incorrect");
    Require(transition.after.reclaimable_bytes == 0U, "physical transition after estimate kept a removed last link");
}

void TestCleanupSelectionAndBatchSeam() {
    auto group = std::make_shared<everytwins::DuplicateGroup>();
    group->id = 401U;
    group->file_size = 4096U;
    group->verification = everytwins::DuplicateVerification::SameSizeCandidate;
    group->files = {
        MakeCandidate(4096U, L"C:\\fixture\\z.bin", 0U),
        MakeCandidate(4096U, L"C:\\fixture\\a.bin", 1U),
        MakeCandidate(4096U, L"C:\\fixture\\m.bin", 2U),
    };

    std::vector<bool> checked(group->files.size(), false);
    Require(
        everytwins::ApplyCleanupGroupSelection(*group, true, checked),
        "cleanup group selection rejected a valid vector");
    Require(checked[0] && !checked[1] && checked[2],
            "group selection did not retain the lexicographically first path");
    Require(
        !everytwins::TrySetCleanupFileSelection(*group, checked, 1U, true),
        "cleanup selection allowed removing the final retained path");
    Require(
        everytwins::TrySetCleanupFileSelection(*group, checked, 0U, false),
        "cleanup selection could not clear a selected file");
    Require(!checked[0] && !checked[1] && checked[2],
            "individual cleanup selection changed the wrong path");

    auto second_group = std::make_shared<everytwins::DuplicateGroup>();
    second_group->id = 402U;
    second_group->file_size = 8192U;
    second_group->verification = everytwins::DuplicateVerification::SameSizeCandidate;
    second_group->files = {
        MakeCandidate(8192U, L"C:\\fixture\\second-a.bin", 3U),
        MakeCandidate(8192U, L"C:\\fixture\\second-b.bin", 4U),
    };
    std::vector<bool> second_checked(second_group->files.size(), false);
    Require(
        everytwins::ApplyCleanupGroupSelection(*second_group, true, second_checked),
        "second cleanup group selection failed");

    const std::vector<std::shared_ptr<const everytwins::DuplicateGroup>> groups = {
        group,
        second_group};
    const std::vector<std::vector<bool>> all_checked = {checked, second_checked};
    const std::vector<everytwins::CleanupSelectionPlan> plans =
        everytwins::BuildCleanupSelectionPlans(groups, all_checked);
    Require(plans.size() == 2U, "cleanup plan builder dropped a selected group");
    Require(plans[0].retained_index == 0U, "cleanup plan retained the wrong first unchecked path");
    Require(plans[0].target_indices.size() == 1U && plans[0].target_indices[0] == 2U,
            "cleanup plan collected the wrong first-group target set");
    Require(plans[1].retained_index == 0U && plans[1].target_indices.size() == 1U &&
                plans[1].target_indices[0] == 1U,
            "cleanup plan collected the wrong second-group target set");
    Require(
        everytwins::BuildCleanupSelectionPlans(groups, {checked}).empty(),
        "cleanup plan builder accepted mismatched result and selection vectors");

    std::vector<std::shared_ptr<const everytwins::DuplicateGroup>> displayed_groups = {group};
    std::vector<bool> expanded = {true};
    std::vector<std::vector<bool>> displayed_checked = {{false, false, true}};
    Require(
        !everytwins::RemoveRecycledPathFromResults(
            displayed_groups,
            expanded,
            displayed_checked,
            group->id,
            L"C:\\fixture\\missing.bin"),
        "result model removed a path that was not present");
    Require(
        everytwins::RemoveRecycledPathFromResults(
            displayed_groups,
            expanded,
            displayed_checked,
            group->id,
            group->files[2U].path),
        "result model did not remove a successfully recycled path");
    Require(displayed_groups.size() == 1U && displayed_groups[0]->files.size() == 2U &&
                displayed_checked[0].size() == 2U && expanded[0],
            "result model lost the remaining group after a successful recycle");

    std::vector<everytwins::CleanupBatchWorkItem> work_items;
    for (const std::size_t target_index : {0U, 2U}) {
        everytwins::CleanupBatchWorkItem work{};
        work.group_id = group->id;
        work.path = group->files[target_index].path;
        work.logical_size = group->files[target_index].size;
        work.group = group;
        work.target_index = target_index;
        work.item.file = group->files[target_index];
        work_items.push_back(std::move(work));
    }

    std::vector<everytwins::CleanupBatchEvent> observed;
    std::vector<everytwins::RecycleBinAuditContext> contexts;
    std::vector<std::shared_ptr<const everytwins::DuplicateGroup>> batch_groups = {group};
    std::vector<bool> batch_expanded = {true};
    std::vector<std::vector<bool>> batch_checked = {{true, false, true}};
    everytwins::RunCleanupBatch(
        work_items,
        L"fixture-cleanup-session",
        123U,
        [&contexts](
            const everytwins::CleanupBatchWorkItem& work,
            const everytwins::RecycleBinAuditContext& context,
            const std::stop_token) {
            contexts.push_back(context);
            everytwins::RecycleBinCleanupResult result{};
            if (work.target_index == 0U) {
                result.status = everytwins::RecycleBinCleanupStatus::Recycled;
                result.moved_to_recycle_bin = true;
            } else {
                result.status = everytwins::RecycleBinCleanupStatus::ShellFailure;
                result.message = L"fixture failure";
            }
            return result;
        },
        [&observed, &batch_groups, &batch_expanded, &batch_checked](
            everytwins::CleanupBatchEvent event) {
            if (!event.completed) {
                if (event.result.Recycled()) {
                    Require(
                        everytwins::RemoveRecycledPathFromResults(
                            batch_groups,
                            batch_expanded,
                            batch_checked,
                            event.group_id,
                            event.path),
                        "successful cleanup event did not update the result model");
                }
            }
            observed.push_back(std::move(event));
        });
    Require(observed.size() == 3U, "cleanup batch did not publish item and terminal events");
    Require(observed[0].result.Recycled(), "cleanup batch did not preserve the success event");
    Require(!observed[1].completed &&
                observed[1].result.status == everytwins::RecycleBinCleanupStatus::ShellFailure,
            "cleanup batch did not preserve the failure event");
    Require(observed[2].completed && observed[2].completed_count == 2U &&
                observed[2].total_count == 2U,
            "cleanup batch published the wrong terminal counts");
    Require(contexts.size() == 2U && contexts[0].session_id == L"fixture-cleanup-session" &&
                contexts[0].selected_estimated_reclaim_before_bytes == 123U &&
                contexts[1].selected_estimated_reclaim_before_bytes == 123U,
            "cleanup batch did not pass stable audit context estimates");
    Require(batch_groups.size() == 1U && batch_groups[0]->files.size() == 2U &&
                batch_groups[0]->files[0].path == group->files[1].path &&
                batch_groups[0]->files[1].path == group->files[2].path,
            "failed cleanup event incorrectly removed a result path");

    std::stop_source cancellation;
    std::size_t cancellation_calls{};
    std::vector<everytwins::CleanupBatchEvent> cancellation_events;
    everytwins::RunCleanupBatch(
        std::vector<everytwins::CleanupBatchWorkItem>{work_items.begin(), work_items.end()},
        L"fixture-cancel-session",
        0U,
        [&cancellation_calls](
            const everytwins::CleanupBatchWorkItem&,
            const everytwins::RecycleBinAuditContext&,
            const std::stop_token) {
            ++cancellation_calls;
            everytwins::RecycleBinCleanupResult result{};
            result.status = everytwins::RecycleBinCleanupStatus::Recycled;
            result.moved_to_recycle_bin = true;
            return result;
        },
        [&cancellation, &cancellation_events](everytwins::CleanupBatchEvent event) {
            if (!event.completed && event.completed_count == 1U) {
                cancellation.request_stop();
            }
            cancellation_events.push_back(std::move(event));
        },
        cancellation.get_token());
    Require(cancellation_calls == 1U, "cleanup batch ignored a cancellation after an item");
    Require(cancellation_events.size() == 2U && cancellation_events.back().completed &&
                cancellation_events.back().completed_count == 1U,
            "cleanup batch did not publish cancellation completion");
}

void TestScanSessionFixtureLifecycleAndTemporaryCleanup() {
    TemporaryFixture fixture;
    SessionEventCollector events;
    const std::vector<everytwins::FileMetadata> candidates = {
        MakeCandidate(4096U, L"D:\\fixture\\metadata-a.bin", 0U),
        MakeCandidate(4096U, L"D:\\fixture\\metadata-b.bin", 1U),
        MakeCandidate(4096U, L"D:\\fixture\\metadata-c.bin", 2U),
        MakeCandidate(1024U, L"D:\\fixture\\metadata-singleton.bin", 3U),
    };

    everytwins::ScanOptions options{};
    options.query.minimum_size_bytes = 0U;
    options.max_in_memory_group_entries = 1U;
    options.verification_mode = everytwins::VerificationMode::MetadataOnly;
    options.temporary_storage_base_directory = fixture.root();

    {
        everytwins::ScanSession session(
            options,
            [&events](const everytwins::ScanEvent& event) {
                events.Record(event);
            },
            [candidates](
                const everytwins::QueryOptions&,
                const everytwins::CandidateCallback& on_candidate,
                const std::stop_token stop_token,
                everytwins::QueryStatistics& statistics,
                everytwins::EverythingError&) {
                return EmitFixtureCandidates(candidates, on_candidate, stop_token, statistics);
            });
        Require(session.Start(), "fixture session did not start");
        Require(!session.Start(), "fixture session accepted a duplicate start");
        events.WaitForState(everytwins::ScanState::Completed, "fixture session did not complete");

        const everytwins::ScanStatistics statistics = session.statistics();
        Require(statistics.query.emitted_candidate_count == candidates.size(), "fixture query count is incorrect");
        Require(statistics.grouping.spilled_group_count == 1U, "fixture session did not spill the oversized group");
        Require(statistics.metadata_candidate_groups == 1U, "fixture session did not emit the metadata candidate group");
        Require(statistics.metadata_candidate_files == 3U, "fixture session emitted the wrong metadata candidate files");
        Require(session.state() == everytwins::ScanState::Completed, "fixture session finished in the wrong state");
        session.RequestPause();
        session.Resume();
        session.RequestStop();
        Require(session.state() == everytwins::ScanState::Completed,
                "terminal fixture session accepted a later control transition");
    }

    const std::vector<everytwins::ScanEvent> observed = events.Snapshot();
    Require(ContainsState(observed, everytwins::ScanState::Discovering), "fixture session did not publish discovery");
    Require(ContainsState(observed, everytwins::ScanState::Scanning), "fixture session did not publish scanning");
    Require(ContainsKind(observed, everytwins::ScanEventKind::Progress), "fixture session did not publish progress");
    Require(ContainsKind(observed, everytwins::ScanEventKind::DuplicateConfirmed), "fixture session did not publish a group");
    Require(ContainsKind(observed, everytwins::ScanEventKind::Completed), "fixture session did not publish completion");
    Require(CountState(observed, everytwins::ScanState::Completed) == 1U,
            "fixture session published duplicate completed-state events");
    Require(CountKind(observed, everytwins::ScanEventKind::Completed) == 1U,
            "fixture session published duplicate completion events");

    bool observed_metadata_group{};
    for (const everytwins::ScanEvent& event : observed) {
        if (event.duplicate_group) {
            Require(
                event.duplicate_group->verification == everytwins::DuplicateVerification::SameSizeCandidate,
                "metadata session group used the wrong verification label");
            Require(event.duplicate_group->files.size() == 3U, "metadata session group has the wrong file count");
            observed_metadata_group = true;
        }
    }
    Require(observed_metadata_group, "fixture session group payload was missing");
    Require(
        CountDirectoryEntries(fixture.root() / L"EveryTwins") == 0U,
        "session temporary storage was not cleaned up");
}

void TestScanSessionFixtureFailure() {
    SessionEventCollector events;
    everytwins::ScanOptions options{};
    options.verification_mode = everytwins::VerificationMode::MetadataOnly;
    everytwins::ScanSession session(
        options,
        [&events](const everytwins::ScanEvent& event) {
            events.Record(event);
        },
        [](
            const everytwins::QueryOptions&,
            const everytwins::CandidateCallback&,
            const std::stop_token,
            everytwins::QueryStatistics&,
            everytwins::EverythingError& error) {
            error.code = everytwins::EverythingErrorCode::IpcUnavailable;
            error.message = L"Fixture source is unavailable.";
            return false;
        });
    Require(session.Start(), "failing fixture session did not start");
    events.WaitForState(everytwins::ScanState::Failed, "failing fixture session did not fail");
    events.WaitForKind(everytwins::ScanEventKind::Failed, "failing fixture session did not publish failure");

    const std::vector<everytwins::ScanEvent> observed = events.Snapshot();
    Require(session.state() == everytwins::ScanState::Failed, "failing fixture session has the wrong state");
    Require(ContainsKind(observed, everytwins::ScanEventKind::Failed), "failing fixture session did not publish failure");
    Require(CountState(observed, everytwins::ScanState::Failed) == 1U,
            "failing fixture session published duplicate failed-state events");
    Require(CountKind(observed, everytwins::ScanEventKind::Failed) == 1U,
            "failing fixture session published duplicate failure events");
    bool observed_message{};
    for (const everytwins::ScanEvent& event : observed) {
        if (event.kind == everytwins::ScanEventKind::Failed &&
            event.message == L"Fixture source is unavailable.") {
            observed_message = true;
        }
    }
    Require(observed_message, "failing fixture session lost the source error message");
}

void TestScanSessionFileErrorIncludesCandidatePath() {
    TemporaryFixture fixture;
    SessionEventCollector events;
    const std::filesystem::path missing_first = fixture.root() / L"missing-first.bin";
    const std::filesystem::path missing_second = fixture.root() / L"missing-second.bin";
    const std::vector<everytwins::FileMetadata> candidates = {
        MakeCandidate(1024U, missing_first.c_str(), 0U),
        MakeCandidate(1024U, missing_second.c_str(), 1U),
    };

    everytwins::ScanOptions options{};
    options.query.minimum_size_bytes = 0U;
    options.verification_mode = everytwins::VerificationMode::FullBlake3;
    options.temporary_storage_base_directory = fixture.root();

    const everytwins::ScanStatistics statistics = RunFixtureSession(options, candidates, events);
    Require(statistics.sample_failures >= 1U, "missing fixture candidates did not report a verification failure");

    const std::vector<everytwins::ScanEvent> observed = events.Snapshot();
    bool observed_candidate_path{};
    for (const everytwins::ScanEvent& event : observed) {
        if (event.kind == everytwins::ScanEventKind::FileError &&
            (event.file_path == missing_first || event.file_path == missing_second)) {
            observed_candidate_path = true;
            break;
        }
    }
    Require(observed_candidate_path, "file-error event lost its candidate path");
}

void TestScanSessionFixturePauseAndResume() {
    TemporaryFixture fixture;
    SessionEventCollector events;
    EnumerationGate gate;
    const std::vector<everytwins::FileMetadata> candidates = {
        MakeCandidate(2048U, L"D:\\fixture\\pause-a.bin", 0U),
        MakeCandidate(2048U, L"D:\\fixture\\pause-b.bin", 1U),
        MakeCandidate(1024U, L"D:\\fixture\\pause-singleton.bin", 2U),
    };

    everytwins::ScanOptions options{};
    options.query.minimum_size_bytes = 0U;
    options.verification_mode = everytwins::VerificationMode::MetadataOnly;
    options.temporary_storage_base_directory = fixture.root();
    everytwins::ScanSession session(
        options,
        [&events](const everytwins::ScanEvent& event) {
            events.Record(event);
        },
        [&gate, candidates](
            const everytwins::QueryOptions&,
            const everytwins::CandidateCallback& on_candidate,
            const std::stop_token stop_token,
            everytwins::QueryStatistics& statistics,
            everytwins::EverythingError&) {
            statistics.native_result_count = static_cast<std::uint64_t>(candidates.size());
            statistics.file_result_count = static_cast<std::uint64_t>(candidates.size());
            for (std::size_t index = 0U; index < 2U; ++index) {
                if (!on_candidate(candidates[index])) {
                    statistics.callback_stopped = true;
                    return true;
                }
                ++statistics.emitted_candidate_count;
            }
            gate.ArriveAndWait(stop_token);
            if (stop_token.stop_requested()) {
                statistics.callback_stopped = true;
                return true;
            }
            if (!on_candidate(candidates[2])) {
                statistics.callback_stopped = true;
                return true;
            }
            ++statistics.emitted_candidate_count;
            return true;
        });
    Require(session.Start(), "pausable fixture session did not start");
    gate.WaitUntilReached("pausable fixture source did not reach the pause boundary");

    session.RequestPause();
    gate.Release();
    events.WaitForState(everytwins::ScanState::Paused, "fixture session did not pause at the candidate boundary");
    Require(session.state() == everytwins::ScanState::Paused, "fixture session pause state was not retained");

    session.Resume();
    events.WaitForState(everytwins::ScanState::Completed, "fixture session did not complete after resume");
    const std::vector<everytwins::ScanEvent> observed = events.Snapshot();
    Require(ContainsState(observed, everytwins::ScanState::Paused), "fixture pause event was missing");
    Require(ContainsState(observed, everytwins::ScanState::Completed), "fixture resume completion was missing");
    Require(ContainsKind(observed, everytwins::ScanEventKind::DuplicateConfirmed), "fixture resume did not process the pending group");
    Require(CountStateChanges(observed, everytwins::ScanState::Scanning) == 1U,
            "fixture resume published duplicate scanning-state events");
}

void TestScanSessionEventOrdering() {
    TemporaryFixture fixture;
    SessionEventCollector events;
    std::mutex pause_sink_mutex;
    std::condition_variable pause_sink_condition;
    bool pause_sink_entered{};
    bool release_pause_sink{};
    std::atomic_bool pause_requested{};
    std::atomic_bool sink_active{};
    std::atomic_bool callbacks_overlapped{};
    std::atomic_bool pause_sink_timed_out{};

    everytwins::ScanOptions options{};
    options.query.minimum_size_bytes = 0U;
    options.verification_mode = everytwins::VerificationMode::MetadataOnly;
    options.temporary_storage_base_directory = fixture.root();

    everytwins::ScanSession* session_address = nullptr;
    everytwins::ScanSession session(
        options,
        [&](const everytwins::ScanEvent& event) {
            if (sink_active.exchange(true, std::memory_order_acq_rel)) {
                callbacks_overlapped.store(true, std::memory_order_release);
            }
            if (event.state == everytwins::ScanState::Discovering &&
                !pause_requested.exchange(true, std::memory_order_acq_rel)) {
                session_address->RequestPause();
            }
            if (event.state == everytwins::ScanState::Paused) {
                std::unique_lock lock(pause_sink_mutex);
                pause_sink_entered = true;
                pause_sink_condition.notify_all();
                if (!pause_sink_condition.wait_for(
                        lock,
                        std::chrono::seconds(5),
                        [&] { return release_pause_sink; })) {
                    pause_sink_timed_out.store(true, std::memory_order_release);
                }
            }
            events.Record(event);
            sink_active.store(false, std::memory_order_release);
        },
        [](
            const everytwins::QueryOptions&,
            const everytwins::CandidateCallback&,
            const std::stop_token,
            everytwins::QueryStatistics&,
            everytwins::EverythingError&) {
            return true;
        });
    session_address = &session;
    Require(session.Start(), "ordered-event fixture session did not start");

    {
        std::unique_lock lock(pause_sink_mutex);
        const bool entered = pause_sink_condition.wait_for(
            lock,
            std::chrono::seconds(5),
            [&] { return pause_sink_entered; });
        Require(entered, "ordered-event fixture did not enter the paused callback");
    }
    session.RequestStop();
    {
        std::scoped_lock lock(pause_sink_mutex);
        release_pause_sink = true;
    }
    pause_sink_condition.notify_all();

    events.WaitForState(
        everytwins::ScanState::Cancelled,
        "ordered-event fixture session did not enter cancelled state");
    const std::vector<everytwins::ScanEvent> observed = events.Snapshot();
    const auto first_state = [&observed](const everytwins::ScanState state) {
        const auto found = std::find_if(
            observed.begin(),
            observed.end(),
            [state](const everytwins::ScanEvent& event) { return event.state == state; });
        return static_cast<std::size_t>(found - observed.begin());
    };
    const std::size_t paused_index = first_state(everytwins::ScanState::Paused);
    const std::size_t cancelling_index = first_state(everytwins::ScanState::Cancelling);
    const std::size_t cancelled_index = first_state(everytwins::ScanState::Cancelled);
    Require(paused_index < cancelling_index && cancelling_index < cancelled_index,
            "scan session delivered state callbacks out of transition order");
    Require(!callbacks_overlapped.load(std::memory_order_acquire),
            "scan session invoked the event sink concurrently");
    Require(!pause_sink_timed_out.load(std::memory_order_acquire),
            "ordered-event fixture timed out while holding the paused callback");
}

void TestScanSessionFixtureCancellation() {
    TemporaryFixture fixture;
    SessionEventCollector events;
    EnumerationGate gate;
    const std::vector<everytwins::FileMetadata> candidates = {
        MakeCandidate(2048U, L"D:\\fixture\\cancel-a.bin", 0U),
        MakeCandidate(2048U, L"D:\\fixture\\cancel-b.bin", 1U),
        MakeCandidate(1024U, L"D:\\fixture\\cancel-singleton.bin", 2U),
    };

    everytwins::ScanOptions options{};
    options.query.minimum_size_bytes = 0U;
    options.verification_mode = everytwins::VerificationMode::MetadataOnly;
    options.temporary_storage_base_directory = fixture.root();
    everytwins::ScanSession session(
        options,
        [&events](const everytwins::ScanEvent& event) {
            events.Record(event);
        },
        [&gate, candidates](
            const everytwins::QueryOptions&,
            const everytwins::CandidateCallback& on_candidate,
            const std::stop_token stop_token,
            everytwins::QueryStatistics& statistics,
            everytwins::EverythingError&) {
            statistics.native_result_count = static_cast<std::uint64_t>(candidates.size());
            statistics.file_result_count = static_cast<std::uint64_t>(candidates.size());
            for (std::size_t index = 0U; index < 2U; ++index) {
                if (!on_candidate(candidates[index])) {
                    statistics.callback_stopped = true;
                    return true;
                }
                ++statistics.emitted_candidate_count;
            }
            gate.ArriveAndWait(stop_token);
            if (stop_token.stop_requested()) {
                statistics.callback_stopped = true;
                return true;
            }
            if (!on_candidate(candidates[2])) {
                statistics.callback_stopped = true;
                return true;
            }
            ++statistics.emitted_candidate_count;
            return true;
        });
    Require(session.Start(), "cancellable fixture session did not start");
    gate.WaitUntilReached("cancellable fixture source did not reach the stop boundary");

    session.RequestStop();
    gate.Release();
    events.WaitForState(everytwins::ScanState::Cancelled, "fixture session did not enter cancelled state");
    const std::vector<everytwins::ScanEvent> observed = events.Snapshot();
    Require(session.state() == everytwins::ScanState::Cancelled, "fixture cancellation state was not retained");
    Require(ContainsState(observed, everytwins::ScanState::Cancelling), "fixture cancellation did not publish cancelling");
    Require(ContainsKind(observed, everytwins::ScanEventKind::Completed), "fixture cancellation did not publish terminal completion");
    Require(CountState(observed, everytwins::ScanState::Cancelled) == 1U,
            "fixture cancellation published duplicate cancelled-state events");
    Require(CountKind(observed, everytwins::ScanEventKind::Completed) == 1U,
            "fixture cancellation published duplicate terminal events");
    Require(!ContainsKind(observed, everytwins::ScanEventKind::DuplicateConfirmed), "fixture cancellation emitted a pending group");
}

void TestScanSessionFixtureSmallFileVerificationModes() {
    TemporaryFixture fixture;
    const auto left_path = fixture.root() / L"left" / L"duplicate.bin";
    const auto right_path = fixture.root() / L"right" / L"duplicate.bin";
    const auto other_path = fixture.root() / L"other" / L"different-name.bin";
    std::error_code error;
    std::filesystem::create_directories(left_path.parent_path(), error);
    Require(!error, "could not create the first disposable session directory");
    std::filesystem::create_directories(right_path.parent_path(), error);
    Require(!error, "could not create the second disposable session directory");
    std::filesystem::create_directories(other_path.parent_path(), error);
    Require(!error, "could not create the third disposable session directory");

    constexpr std::size_t file_size = 1024U;
    const std::vector<std::uint8_t> bytes = MakeFixtureBytes(file_size);
    WriteFixtureBytes(left_path, bytes);
    WriteFixtureBytes(right_path, bytes);
    WriteFixtureBytes(other_path, bytes);
    const std::vector<everytwins::FileMetadata> candidates = {
        SnapshotFixtureCandidate(left_path, 0U),
        SnapshotFixtureCandidate(right_path, 1U),
        SnapshotFixtureCandidate(other_path, 2U),
    };

    const auto make_options = [&fixture](const everytwins::VerificationMode mode) {
        everytwins::ScanOptions options{};
        options.query.minimum_size_bytes = 0U;
        options.verification_mode = mode;
        options.require_matching_file_names = true;
        options.temporary_storage_base_directory = fixture.root();
        return options;
    };

    SessionEventCollector sample_events;
    const everytwins::ScanStatistics sample_statistics = RunFixtureSession(
        make_options(everytwins::VerificationMode::SampleHashOnly),
        candidates,
        sample_events);
    const auto sample_group = FirstDuplicateGroup(sample_events.Snapshot());
    Require(sample_statistics.sample_files_hashed == 3U, "sample mode did not hash every small fixture file");
    Require(sample_statistics.sample_matched_groups == 1U, "same-name filter did not partition sample groups");
    Require(sample_statistics.sample_matched_candidates == 2U, "sample mode matched the wrong candidate count");
    Require(sample_statistics.full_hash_files_hashed == 0U, "sample mode unexpectedly ran a second full hash");
    Require(sample_statistics.confirmed_duplicate_groups == 1U, "sample mode did not confirm the full-coverage group");
    Require(
        sample_group && sample_group->verification == everytwins::DuplicateVerification::FullBlake3,
        "small sample mode did not reuse its complete BLAKE3 result");
    Require(sample_group->files.size() == 2U, "small sample mode ignored same-file-name filtering");
    Require(
        sample_group->verified_identities.size() == sample_group->files.size(),
        "full-coverage sample group did not retain final file identities");

    SessionEventCollector full_events;
    const everytwins::ScanStatistics full_statistics = RunFixtureSession(
        make_options(everytwins::VerificationMode::FullBlake3),
        candidates,
        full_events);
    const auto full_group = FirstDuplicateGroup(full_events.Snapshot());
    Require(full_statistics.sample_files_hashed == 3U, "full mode did not run the first-stage hash");
    Require(full_statistics.full_hash_reused == 2U, "full mode did not reuse small-file complete coverage");
    Require(full_statistics.full_hash_files_hashed == 0U, "full mode re-read small complete-coverage files");
    Require(
        full_group && full_group->verification == everytwins::DuplicateVerification::FullBlake3,
        "full mode did not publish a BLAKE3-confirmed group");
    Require(full_group->files.size() == 2U, "full mode emitted the wrong same-name group");
    Require(
        full_group->verified_identities.size() == full_group->files.size(),
        "full BLAKE3 group did not retain final file identities");
    Require(
        full_group->verified_at.time_since_epoch().count() != 0,
        "full BLAKE3 group did not retain its verification time");

    SessionEventCollector byte_events;
    const everytwins::ScanStatistics byte_statistics = RunFixtureSession(
        make_options(everytwins::VerificationMode::ByteForByte),
        candidates,
        byte_events);
    const auto byte_group = FirstDuplicateGroup(byte_events.Snapshot());
    Require(
        byte_statistics.sample_files_hashed == 0U,
        "strict mode sampled small files instead of comparing them directly");
    Require(byte_statistics.full_hash_files_hashed == 0U, "strict mode unexpectedly ran a full BLAKE3 hash");
    Require(byte_statistics.byte_comparison_attempts == 1U, "strict mode did not compare the same-name small-file pair");
    Require(byte_statistics.byte_comparison_bytes == file_size, "strict small-file comparison read the wrong byte count");
    Require(
        byte_group && byte_group->verification == everytwins::DuplicateVerification::ByteForByte,
        "strict mode did not publish a byte-confirmed group");
    Require(byte_group->files.size() == 2U, "strict mode emitted the wrong same-name group");
    Require(
        byte_group->verified_identities.size() == byte_group->files.size(),
        "byte-for-byte group did not retain final file identities");
}

void TestScanSessionFixtureLargeFileVerificationPipelines() {
    TemporaryFixture fixture;
    const auto first_path = fixture.root() / L"large-first.bin";
    const auto second_path = fixture.root() / L"large-second.bin";
    const std::uint64_t file_size = everytwins::StorageClassifier::FullReadThreshold(
        everytwins::StorageClassifier::Classify(first_path)) + 1U;
    const std::vector<std::uint8_t> bytes = MakeFixtureBytes(static_cast<std::size_t>(file_size));
    WriteFixtureBytes(first_path, bytes);
    WriteFixtureBytes(second_path, bytes);
    const std::vector<everytwins::FileMetadata> candidates = {
        SnapshotFixtureCandidate(first_path, 0U),
        SnapshotFixtureCandidate(second_path, 1U),
    };

    const auto make_options = [&fixture](const everytwins::VerificationMode mode) {
        everytwins::ScanOptions options{};
        options.query.minimum_size_bytes = 0U;
        options.verification_mode = mode;
        options.temporary_storage_base_directory = fixture.root();
        return options;
    };

    SessionEventCollector full_events;
    const everytwins::ScanStatistics full_statistics = RunFixtureSession(
        make_options(everytwins::VerificationMode::FullBlake3),
        candidates,
        full_events);
    const auto full_group = FirstDuplicateGroup(full_events.Snapshot());
    Require(full_statistics.sample_files_hashed == 2U, "large full mode did not sample both candidates first");
    Require(full_statistics.full_hash_files_hashed == 2U, "large full mode did not fully hash sample matches");
    Require(
        full_statistics.full_hash_reused == 0U,
        "large full mode misclassified sampled candidates as complete coverage");
    Require(
        full_statistics.full_hash_bytes_read == file_size * 2U,
        "large full mode read the wrong full-hash byte count");
    Require(
        full_group && full_group->verification == everytwins::DuplicateVerification::FullBlake3,
        "large full mode did not publish a BLAKE3-confirmed group");

    SessionEventCollector byte_events;
    const everytwins::ScanStatistics byte_statistics = RunFixtureSession(
        make_options(everytwins::VerificationMode::ByteForByte),
        candidates,
        byte_events);
    const auto byte_group = FirstDuplicateGroup(byte_events.Snapshot());
    Require(byte_statistics.sample_files_hashed == 2U, "large strict mode did not sample both candidates first");
    Require(byte_statistics.full_hash_files_hashed == 0U, "large strict mode unexpectedly ran full BLAKE3 hashing");
    Require(byte_statistics.byte_comparison_attempts == 1U, "large strict mode did not compare the sample-matched pair");
    Require(byte_statistics.byte_comparison_bytes == file_size, "large strict mode compared the wrong byte count");
    Require(
        byte_group && byte_group->verification == everytwins::DuplicateVerification::ByteForByte,
        "large strict mode did not publish a byte-confirmed group");
}

void TestFormatTextNoCascadingPlaceholder() {
    const std::wstring formatted = everytwins::FormatText(
        everytwins::TextId::CoreEverythingConfigureFailedTemplate,
        {L"C:\\folder\\{1}\\item", L"ERR_OK"});
    Require(
        formatted.find(L"C:\\folder\\{1}\\item") != std::wstring::npos,
        "FormatText re-substituted a placeholder token inside an earlier argument");
}

void TestNonAsciiCaseInsensitiveFileNamePartition() {
    TemporaryFixture fixture;
    const std::filesystem::path first_path = fixture.root() / L"Caf\u00e9.bin";
    const std::filesystem::path second_path = fixture.root() / L"CAF\u00c9.bin";
    // Note: NTFS in one directory treats Café.bin and CAFÉ.bin as the same entry,
    // so place them in separate subdirectories.
    const std::filesystem::path dir_a = fixture.root() / L"a";
    const std::filesystem::path dir_b = fixture.root() / L"b";
    std::filesystem::create_directory(dir_a);
    std::filesystem::create_directory(dir_b);
    const std::filesystem::path file_a = dir_a / first_path.filename();
    const std::filesystem::path file_b = dir_b / second_path.filename();
    {
        std::ofstream out_a(file_a, std::ios::binary);
        std::ofstream out_b(file_b, std::ios::binary);
        const std::string payload(128U, 'Z');
        out_a.write(payload.data(), static_cast<std::streamsize>(payload.size()));
        out_b.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    }

    const auto make_meta = [](const std::filesystem::path& path, const std::size_t seq) {
        everytwins::FileMetadata meta{};
        meta.path = path;
        meta.size = 128U;
        WIN32_FILE_ATTRIBUTE_DATA data{};
        Require(::GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) != FALSE, "GetFileAttributesExW failed");
        meta.modified_time = data.ftLastWriteTime;
        meta.attributes = data.dwFileAttributes;
        meta.query_sequence = seq;
        return meta;
    };

    std::vector<everytwins::FileMetadata> candidates = {
        make_meta(file_a, 0U),
        make_meta(file_b, 1U),
    };

    SessionEventCollector collector;
    everytwins::ScanOptions options{};
    options.temporary_storage_base_directory = fixture.root();
    options.verification_mode = everytwins::VerificationMode::MetadataOnly;
    options.require_matching_file_names = true;

    everytwins::ScanSession session(
        std::move(options),
        [&collector](const everytwins::ScanEvent& event) { collector.Record(event); },
        [&candidates](
            const everytwins::QueryOptions&,
            const everytwins::CandidateCallback& on_candidate,
            const std::stop_token,
            everytwins::QueryStatistics& stats,
            everytwins::EverythingError&) {
            for (const auto& candidate : candidates) {
                ++stats.emitted_candidate_count;
                if (!on_candidate(candidate)) {
                    break;
                }
            }
            return true;
        });

    Require(session.Start(), "ScanSession::Start failed");
    collector.WaitForState(everytwins::ScanState::Completed, "non-ASCII filename scan did not complete");
    Require(
        session.statistics().metadata_candidate_groups == 1U,
        "non-ASCII case-insensitive filenames were not grouped together");
}

void TestRecycleBinPreflightRejectsCaseVariantSamePath() {
    TemporaryFixture fixture;
    const std::filesystem::path target = fixture.root() / L"KeepMe.bin";
    {
        std::ofstream out(target, std::ios::binary);
        out << "same-file";
    }
    everytwins::FileMetadata meta{};
    meta.path = target;
    meta.size = 9U;
    WIN32_FILE_ATTRIBUTE_DATA data{};
    Require(::GetFileAttributesExW(target.c_str(), GetFileExInfoStandard, &data) != FALSE, "GetFileAttributesExW failed");
    meta.modified_time = data.ftLastWriteTime;
    meta.attributes = data.dwFileAttributes;

    std::wstring upper = target.native();
    for (wchar_t& ch : upper) {
        if (ch >= L'a' && ch <= L'z') {
            ch = static_cast<wchar_t>(ch - L'a' + L'A');
        }
    }
    everytwins::FileMetadata retained = meta;
    retained.path = std::filesystem::path(upper);

    everytwins::RecycleBinCleanupItem item{};
    item.file = meta;
    item.retained_file = retained;
    item.verification = everytwins::DuplicateVerification::SameSizeCandidate;
    item.user_confirmed_candidate = true;

    const everytwins::RecycleBinCleanupResult preflight = everytwins::PreflightRecycleBinCleanup(item);
    Require(
        preflight.status == everytwins::RecycleBinCleanupStatus::InvalidRequest,
        "PreflightRecycleBinCleanup did not reject case-variant retained/target path");
}

void TestCleanupBatchPreCancelledStopToken() {
    everytwins::CleanupBatchWorkItem item{};
    item.group_id = 1U;
    item.target_index = 0U;
    item.path = L"C:\\nonexistent\\a.bin";
    item.logical_size = 10U;

    std::stop_source stop_source;
    stop_source.request_stop();

    std::size_t executor_calls = 0U;
    std::size_t event_calls = 0U;
    bool saw_completed = false;
    everytwins::RunCleanupBatch(
        {item},
        L"test-session",
        10U,
        [&](const everytwins::CleanupBatchWorkItem&, const everytwins::RecycleBinAuditContext&, std::stop_token) {
            ++executor_calls;
            return everytwins::RecycleBinCleanupResult{};
        },
        [&](const everytwins::CleanupBatchEvent& event) {
            ++event_calls;
            if (event.completed) {
                saw_completed = true;
            }
        },
        stop_source.get_token());

    Require(
        executor_calls == 0U && event_calls == 1U && saw_completed,
        "pre-cancelled stop_token should skip executor and emit only the completion event");
}

void TestByteForByteBrokenRepresentativeDoesNotPoisonBucket() {
    TemporaryFixture fixture;
    const std::filesystem::path missing_first = fixture.root() / L"a_missing.bin";
    const std::filesystem::path valid_second = fixture.root() / L"b_valid.bin";
    const std::filesystem::path valid_third = fixture.root() / L"c_valid.bin";
    {
        std::ofstream out2(valid_second, std::ios::binary);
        std::ofstream out3(valid_third, std::ios::binary);
        const std::string payload(256U, 'Q');
        out2.write(payload.data(), static_cast<std::streamsize>(payload.size()));
        out3.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    }

    const auto make_meta = [](const std::filesystem::path& path, const FILETIME& mtime, const std::size_t seq) {
        everytwins::FileMetadata meta{};
        meta.path = path;
        meta.size = 256U;
        meta.modified_time = mtime;
        meta.attributes = FILE_ATTRIBUTE_ARCHIVE;
        meta.query_sequence = seq;
        return meta;
    };

    WIN32_FILE_ATTRIBUTE_DATA data{};
    Require(::GetFileAttributesExW(valid_second.c_str(), GetFileExInfoStandard, &data) != FALSE, "GetFileAttributesExW failed");

    std::vector<everytwins::FileMetadata> candidates = {
        make_meta(missing_first, data.ftLastWriteTime, 0U),
        make_meta(valid_second, data.ftLastWriteTime, 1U),
        make_meta(valid_third, data.ftLastWriteTime, 2U),
    };

    SessionEventCollector collector;
    everytwins::ScanOptions options{};
    options.temporary_storage_base_directory = fixture.root();
    options.verification_mode = everytwins::VerificationMode::ByteForByte;

    std::shared_ptr<const everytwins::DuplicateGroup> confirmed_group;
    std::vector<std::filesystem::path> error_paths;
    everytwins::ScanSession session(
        std::move(options),
        [&](const everytwins::ScanEvent& event) {
            if (event.kind == everytwins::ScanEventKind::DuplicateConfirmed && event.duplicate_group) {
                confirmed_group = event.duplicate_group;
            } else if (event.kind == everytwins::ScanEventKind::FileError) {
                error_paths.push_back(event.file_path);
            }
            collector.Record(event);
        },
        [&](
            const everytwins::QueryOptions&,
            const everytwins::CandidateCallback& on_candidate,
            const std::stop_token,
            everytwins::QueryStatistics& stats,
            everytwins::EverythingError&) {
            for (const auto& candidate : candidates) {
                ++stats.emitted_candidate_count;
                if (!on_candidate(candidate)) {
                    break;
                }
            }
            return true;
        });

    Require(session.Start(), "ScanSession::Start failed");
    collector.WaitForState(everytwins::ScanState::Completed, "broken representative scan did not complete");
    Require(
        confirmed_group && confirmed_group->files.size() == 2U,
        "broken representative prevented remaining identical files from being confirmed");
    Require(
        error_paths.size() == 1U && error_paths.front() == missing_first,
        "FileError was not attributed to the missing representative file");
}

void TestLongPathHashingAndComparison() {
    TemporaryFixture fixture;
    std::filesystem::path deep_dir = fixture.root();
    for (int i = 0; i < 12; ++i) {
        deep_dir /= L"subdir_long_segment_1234567890";
        const std::wstring ext = L"\\\\?\\" + deep_dir.native();
        if (::CreateDirectoryW(ext.c_str(), nullptr) == FALSE) {
            const DWORD err = ::GetLastError();
            Require(err == ERROR_ALREADY_EXISTS, "CreateDirectoryW failed for long path fixture");
        }
    }
    const std::filesystem::path file_a = deep_dir / L"alpha_long_file.bin";
    const std::filesystem::path file_b = deep_dir / L"beta_long_file.bin";
    Require(file_a.native().size() > 260U, "test path did not exceed MAX_PATH");

    const std::wstring ext_a = L"\\\\?\\" + file_a.native();
    const std::wstring ext_b = L"\\\\?\\" + file_b.native();
    const auto write_long = [](const std::wstring& ext_path) {
        const HANDLE h = ::CreateFileW(
            ext_path.c_str(),
            GENERIC_WRITE,
            0U,
            nullptr,
            CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        Require(h != INVALID_HANDLE_VALUE, "CreateFileW write failed on long path");
        const std::string data(512U, 'L');
        DWORD written{};
        const BOOL ok = ::WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
        ::CloseHandle(h);
        Require(ok != FALSE && written == data.size(), "WriteFile failed on long path");
    };
    write_long(ext_a);
    write_long(ext_b);

    WIN32_FILE_ATTRIBUTE_DATA attr_a{};
    WIN32_FILE_ATTRIBUTE_DATA attr_b{};
    Require(::GetFileAttributesExW(ext_a.c_str(), GetFileExInfoStandard, &attr_a) != FALSE, "GetFileAttributesExW failed");
    Require(::GetFileAttributesExW(ext_b.c_str(), GetFileExInfoStandard, &attr_b) != FALSE, "GetFileAttributesExW failed");

    everytwins::FileMetadata meta_a{file_a, 512U, attr_a.ftLastWriteTime, attr_a.dwFileAttributes, 0U};
    everytwins::FileMetadata meta_b{file_b, 512U, attr_b.ftLastWriteTime, attr_b.dwFileAttributes, 1U};

    const everytwins::FullHashResult hash_a = everytwins::FullFileHasher{}.Hash(meta_a);
    Require(hash_a.Succeeded(), "FullFileHasher failed on >260 char path");

    const everytwins::ByteComparisonResult cmp = everytwins::ByteComparator{}.Compare(meta_a, meta_b);
    Require(cmp.Succeeded() && cmp.contents_equal, "ByteComparator failed on >260 char path");
}

void TestCandidateScopeIgnoresEmptyPaths() {
    everytwins::QueryOptions options{};
    options.include_paths = {L""};
    options.exclude_paths = {L""};
    const everytwins::CandidateScope scope(options);
    Require(scope.IsInScope(L"C:\\Photos\\a.jpg"), "empty include/exclude path broke CandidateScope");
}

void TestGroupingPushFailureResetsGroup() {
    everytwins::GroupingOptions options{};
    options.scan_order = everytwins::ScanOrder::SizeDescending;
    everytwins::SizeCandidateGroupBuilder builder(options);
    everytwins::GroupingStatistics stats{};
    everytwins::GroupingError error{};

    std::vector<ObservedGroup> emitted;
    const auto on_group = [&emitted](const everytwins::SizeCandidateGroup& group) {
        emitted.push_back(ObserveGroup(group));
        return true;
    };

    Require(
        builder.Push(MakeCandidate(100U, L"C:\\a.bin", 0U), on_group, stats, error) ==
            everytwins::GroupingOutcome::Continue,
        "first push failed");
    Require(
        builder.Push(MakeCandidate(200U, L"C:\\b.bin", 1U), on_group, stats, error) ==
            everytwins::GroupingOutcome::Failed,
        "expected InputOrderViolation");
    RequireErrorCode(error.code, everytwins::GroupingErrorCode::InputOrderViolation, "wrong error code");
    Require(
        builder.Finish(on_group, stats, error) == everytwins::GroupingOutcome::Continue,
        "Finish after failed Push failed");
    Require(emitted.empty(), "Finish emitted a partial group after Push failure");
}

} // namespace

int main() {
    struct TestCase final {
        const char* name;
        void (*run)();
    };
    constexpr std::array<TestCase, 34U> tests = {{
        {"descending grouping", &TestDescendingGrouping},
        {"ascending grouping", &TestAscendingGrouping},
        {"input order violation", &TestInputOrderViolation},
        {"spilled group and cleanup", &TestSpilledGroupAndCleanup},
        {"spill requires temporary storage", &TestSpillRequiresTemporaryStorage},
        {"candidate scope boundaries", &TestCandidateScopeBoundaries},
        {"Everything search expression sort", &TestEverythingSearchExpressionSort},
        {"connection failure", &TestConnectionFailure},
        {"invalid candidate callback", &TestInvalidCandidateCallback},
        {"sample fingerprint windows and identity", &TestSampleFingerprintWindowsAndIdentity},
        {"sample stale candidate and cancellation", &TestSampleStaleCandidateAndCancellation},
        {"small full coverage and storage thresholds", &TestSmallFileFullCoverageAndStorageThresholds},
        {"full BLAKE3 vectors and identity", &TestFullBlake3VectorsAndIdentity},
        {"full hash cancellation and stale candidate", &TestFullHashCancellationAndStaleCandidate},
        {"byte comparison and identity", &TestByteComparisonAndIdentity},
        {"recycle-bin preflight and audit", &TestRecycleBinPreflightAndAudit},
        {"physical space hard-link accounting", &TestPhysicalSpaceHardLinkAccounting},
        {"cleanup selection and batch seam", &TestCleanupSelectionAndBatchSeam},
        {"scan session fixture lifecycle and cleanup", &TestScanSessionFixtureLifecycleAndTemporaryCleanup},
        {"scan session fixture failure", &TestScanSessionFixtureFailure},
        {"scan session file errors retain candidate paths", &TestScanSessionFileErrorIncludesCandidatePath},
        {"scan session fixture pause and resume", &TestScanSessionFixturePauseAndResume},
        {"scan session event ordering", &TestScanSessionEventOrdering},
        {"scan session fixture cancellation", &TestScanSessionFixtureCancellation},
        {"scan session small-file verification modes", &TestScanSessionFixtureSmallFileVerificationModes},
        {"scan session large-file verification pipelines", &TestScanSessionFixtureLargeFileVerificationPipelines},
        {"FormatText no cascading placeholder", &TestFormatTextNoCascadingPlaceholder},
        {"non-ASCII case-insensitive filename partition", &TestNonAsciiCaseInsensitiveFileNamePartition},
        {"recycle-bin preflight rejects case-variant same path", &TestRecycleBinPreflightRejectsCaseVariantSamePath},
        {"cleanup batch pre-cancelled stop token", &TestCleanupBatchPreCancelledStopToken},
        {"byte-for-byte broken representative does not poison bucket", &TestByteForByteBrokenRepresentativeDoesNotPoisonBucket},
        {"long path hashing and comparison", &TestLongPathHashingAndComparison},
        {"candidate scope ignores empty paths", &TestCandidateScopeIgnoresEmptyPaths},
        {"grouping push failure resets group", &TestGroupingPushFailureResetsGroup},
    }};

    std::size_t failures{};
    for (const TestCase& test : tests) {
        try {
            test.run();
            std::cout << "PASS " << test.name << '\n';
        } catch (const std::exception& exception) {
            ++failures;
            std::cerr << "FAIL " << test.name << ": " << exception.what() << '\n';
        }
    }

    if (failures != 0U) {
        std::cerr << failures << " test(s) failed.\n";
        return 1;
    }

    std::cout << "All EveryTwins core tests passed.\n";
    return 0;
}
