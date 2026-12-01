#include "everytwins/scan_session.h"
#include "everytwins/localization.h"

#include "everytwins/byte_comparator.h"
#include "everytwins/sample_hasher.h"
#include "everytwins/size_candidate_group.h"
#include "everytwins/storage_class.h"
#include "win32_internal.h"

#include <algorithm>
#include <chrono>
#include <limits>
#include <map>
#include <optional>
#include <utility>

namespace everytwins {
namespace {

struct SampleCandidate final {
    FileMetadata metadata{};
    SampleHashValue fingerprint{};
    HashCoverage coverage{HashCoverage::Sampled};
    FileIdentity full_identity{};
};

struct VerifiedCandidate final {
    FileMetadata metadata{};
    FullHashValue fingerprint{};
    FileIdentity full_identity{};
};

struct DirectByteBucket final {
    std::vector<FileMetadata> files{};
    std::vector<FileIdentity> verified_identities{};
};

std::uint64_t SaturatingMultiply(const std::uint64_t left, const std::uint64_t right) {
    if (left == 0U || right == 0U) {
        return 0U;
    }
    const std::uint64_t maximum = (std::numeric_limits<std::uint64_t>::max)();
    return left > maximum / right ? maximum : left * right;
}

std::wstring DescribeSampleFailure(const SampleHashResult& result) {
    if (!result.message.empty()) {
        return result.message;
    }
    return Text(TextId::CoreScanSampleFailed);
}

std::wstring DescribeFullHashFailure(const FullHashResult& result) {
    if (!result.message.empty()) {
        return result.message;
    }
    return Text(TextId::CoreScanFullHashFailed);
}

std::wstring DescribeByteComparisonFailure(const ByteComparisonResult& result) {
    if (!result.message.empty()) {
        return result.message;
    }
    return Text(TextId::CoreScanByteComparisonFailed);
}

std::wstring FileNameKey(const FileMetadata& candidate) {
    return detail::LowercaseInvariant(candidate.path.filename().native());
}

std::wstring BucketKey(
    const std::wstring& fingerprint,
    const FileMetadata& candidate,
    const bool require_matching_file_names) {
    if (!require_matching_file_names) {
        return fingerprint;
    }
    return fingerprint + L'\x1f' + FileNameKey(candidate);
}

[[nodiscard]] bool CanTransition(const ScanState current, const ScanState next) {
    if (current == next) {
        return current != ScanState::Completed && current != ScanState::Cancelled &&
               current != ScanState::Failed;
    }
    switch (current) {
    case ScanState::Created:
        return next == ScanState::Discovering || next == ScanState::Failed;
    case ScanState::Discovering:
        return next == ScanState::Scanning || next == ScanState::Paused ||
               next == ScanState::Cancelling || next == ScanState::Completed ||
               next == ScanState::Cancelled || next == ScanState::Failed;
    case ScanState::Scanning:
        return next == ScanState::Paused || next == ScanState::Cancelling ||
               next == ScanState::Completed || next == ScanState::Cancelled ||
               next == ScanState::Failed;
    case ScanState::Paused:
        return next == ScanState::Discovering || next == ScanState::Scanning ||
               next == ScanState::Cancelling || next == ScanState::Cancelled ||
               next == ScanState::Failed;
    case ScanState::Cancelling:
        return next == ScanState::Cancelled;
    case ScanState::Completed:
    case ScanState::Cancelled:
    case ScanState::Failed:
        return false;
    }
    return false;
}

} // namespace

ScanSession::ScanSession(
    ScanOptions options,
    ScanEventSink event_sink,
    ScanCandidateEnumerator candidate_enumerator)
    : options_(std::move(options)),
      event_sink_(std::move(event_sink)),
      candidate_enumerator_(std::move(candidate_enumerator)) {
}

ScanSession::~ScanSession() {
    RequestStop();
    if (worker_.joinable()) {
        worker_.join();
    }
}

bool ScanSession::Start() {
    {
        std::scoped_lock lock(mutex_);
        if (state_ != ScanState::Created) {
            return false;
        }
        state_ = ScanState::Discovering;
        state_message_ = Text(TextId::CoreScanConnecting);
        QueueEventLocked(ScanEventKind::StateChanged, state_message_);
    }
    DispatchEvents();
    bool cancel_immediately = false;
    {
        std::scoped_lock lock(mutex_);
        if (state_ == ScanState::Cancelling) {
            state_ = ScanState::Cancelled;
            state_message_ = Text(TextId::CoreScanStopped);
            QueueEventLocked(ScanEventKind::Completed, state_message_);
            cancel_immediately = true;
        } else {
            worker_ = std::jthread([this](const std::stop_token stop_token) {
                Run(stop_token);
            });
            if (state_ == ScanState::Cancelling) {
                worker_.request_stop();
            }
        }
    }
    if (cancel_immediately) {
        DispatchEvents();
    }
    return true;
}

void ScanSession::RequestPause() {
    std::scoped_lock lock(mutex_);
    if (state_ == ScanState::Discovering || state_ == ScanState::Scanning) {
        pause_requested_ = true;
    }
}

void ScanSession::Resume() {
    bool publish_resumed{};
    {
        std::scoped_lock lock(mutex_);
        if (!pause_requested_ && state_ != ScanState::Paused) {
            return;
        }
        pause_requested_ = false;
        if (state_ == ScanState::Paused) {
            state_ = state_before_pause_ == ScanState::Discovering
                ? ScanState::Discovering
                : ScanState::Scanning;
            state_message_ = state_ == ScanState::Discovering
                ? Text(TextId::CoreScanDiscovering)
                : Text(TextId::CoreScanVerifying);
            QueueEventLocked(ScanEventKind::StateChanged, state_message_);
            publish_resumed = true;
        }
    }
    pause_condition_.notify_all();
    if (publish_resumed) {
        DispatchEvents();
    }
}

void ScanSession::RequestStop() {
    bool publish_cancelling{};
    {
        std::scoped_lock lock(mutex_);
        if (state_ == ScanState::Created || state_ == ScanState::Completed ||
            state_ == ScanState::Cancelled || state_ == ScanState::Failed) {
            return;
        }
        pause_requested_ = false;
        if (state_ != ScanState::Cancelling) {
            state_ = ScanState::Cancelling;
            state_message_ = Text(TextId::CoreScanStopping);
            QueueEventLocked(ScanEventKind::StateChanged, state_message_);
            publish_cancelling = true;
        }
        if (worker_.joinable()) {
            worker_.request_stop();
        }
    }
    pause_condition_.notify_all();
    if (publish_cancelling) {
        DispatchEvents();
    }
}

ScanState ScanSession::state() const {
    std::scoped_lock lock(mutex_);
    return state_;
}

ScanStatistics ScanSession::statistics() const {
    std::scoped_lock lock(mutex_);
    return statistics_;
}

void ScanSession::Run(const std::stop_token stop_token) {
    if (stop_token.stop_requested()) {
        SetState(
            ScanState::Cancelled,
            Text(TextId::CoreScanStopped),
            ScanEventKind::Completed);
        return;
    }

    GroupingError grouping_error{};
    const auto temporary_storage = SessionTemporaryStorage::Create(
        options_.temporary_storage_base_directory,
        grouping_error);
    if (!temporary_storage) {
        Fail(grouping_error.message);
        return;
    }

    EverythingClient client;
    EverythingError everything_error{};
    if (!candidate_enumerator_) {
        EverythingCapabilities capabilities{};
        if (!client.Connect(capabilities, everything_error)) {
            Fail(everything_error.message);
            return;
        }
    }

    if (!WaitForWorkerPermission(stop_token)) {
        SetState(
            ScanState::Cancelled,
            Text(TextId::CoreScanStopped),
            ScanEventKind::Completed);
        return;
    }

    SetState(ScanState::Discovering, Text(TextId::CoreScanDiscovering));

    GroupingOptions grouping_options{};
    grouping_options.scan_order = options_.query.scan_order;
    grouping_options.max_in_memory_group_entries = options_.max_in_memory_group_entries;
    grouping_options.temporary_storage = temporary_storage;
    SizeCandidateGroupBuilder group_builder(std::move(grouping_options));

    QueryStatistics query_statistics{};
    GroupingStatistics grouping_statistics{};
    bool group_callback_failed{};
    bool group_callback_stopped{};
    const auto on_group = [&](const SizeCandidateGroup& group) {
        if (!ProcessSizeGroup(group, stop_token, grouping_error)) {
            if (stop_token.stop_requested()) {
                group_callback_stopped = true;
            } else {
                group_callback_failed = true;
            }
            return false;
        }
        return true;
    };

    const auto on_candidate = [&](const FileMetadata& candidate) {
        if (!WaitForWorkerPermission(stop_token)) {
            group_callback_stopped = true;
            return false;
        }
        const GroupingOutcome outcome =
            group_builder.Push(candidate, on_group, grouping_statistics, grouping_error);
        if (outcome == GroupingOutcome::Failed) {
            group_callback_failed = true;
            return false;
        }
        if (outcome == GroupingOutcome::Stop) {
            group_callback_stopped = true;
            return false;
        }
        return true;
    };
    const bool enumerated = candidate_enumerator_
        ? candidate_enumerator_(
              options_.query,
              on_candidate,
              stop_token,
              query_statistics,
              everything_error)
        : client.EnumerateSizeDuplicateCandidates(
              options_.query,
              on_candidate,
              query_statistics,
              everything_error);

    UpdateStatistics([&](ScanStatistics& statistics) {
        statistics.query = query_statistics;
        statistics.grouping = grouping_statistics;
    });

    if (stop_token.stop_requested()) {
        SetState(
            ScanState::Cancelled,
            Text(TextId::CoreScanStopped),
            ScanEventKind::Completed);
        return;
    }
    if (!enumerated) {
        Fail(everything_error.message);
        return;
    }
    if (group_callback_failed) {
        Fail(grouping_error.message);
        return;
    }
    if (!group_callback_stopped) {
        const GroupingOutcome finish_outcome =
            group_builder.Finish(on_group, grouping_statistics, grouping_error);
        UpdateStatistics([&](ScanStatistics& statistics) {
            statistics.grouping = grouping_statistics;
        });
        if (stop_token.stop_requested()) {
            SetState(
                ScanState::Cancelled,
                Text(TextId::CoreScanStopped),
                ScanEventKind::Completed);
            return;
        }
        if (finish_outcome == GroupingOutcome::Failed || group_callback_failed) {
            Fail(grouping_error.message);
            return;
        }
    }

    if (stop_token.stop_requested() || state() == ScanState::Cancelling) {
        SetState(
            ScanState::Cancelled,
            Text(TextId::CoreScanStopped),
            ScanEventKind::Completed);
    } else {
        SetState(
            ScanState::Completed,
            Text(TextId::CoreScanCompleted),
            ScanEventKind::Completed);
    }
}

bool ScanSession::ProcessSizeGroup(
    const SizeCandidateGroup& group,
    const std::stop_token stop_token,
    GroupingError& error) {
    if (!WaitForWorkerPermission(stop_token)) {
        return false;
    }

    SetState(ScanState::Scanning, Text(TextId::CoreScanVerifying));
    UpdateStatistics([&](ScanStatistics& statistics) {
        ++statistics.candidate_groups_started;
        statistics.current_path.clear();
        statistics.current_file_bytes_read = 0U;
        statistics.current_file_total_bytes = 0U;
    });
    PublishProgressIfDue(true);

    const auto mark_group_completed = [this] {
        UpdateStatistics([](ScanStatistics& statistics) {
            ++statistics.candidate_groups_completed;
            statistics.current_path.clear();
            statistics.current_file_bytes_read = 0U;
            statistics.current_file_total_bytes = 0U;
        });
        PublishProgressIfDue(true);
    };
    const auto publish_group = [this, &group](
                                   std::vector<FileMetadata> files,
                                   std::vector<FileIdentity> verified_identities,
                                   const DuplicateVerification verification,
                                   const FullHashValue& full_hash,
                                   const bool confirmed) {
        auto duplicate_group = std::make_shared<DuplicateGroup>();
        duplicate_group->id = next_duplicate_group_id_++;
        duplicate_group->file_size = group.size();
        duplicate_group->full_hash = full_hash;
        duplicate_group->verification = verification;
        duplicate_group->files = std::move(files);
        if (verified_identities.size() == duplicate_group->files.size()) {
            duplicate_group->verified_identities = std::move(verified_identities);
        }
        if (confirmed) {
            duplicate_group->verified_at = std::chrono::system_clock::now();
            const std::uint64_t file_count = static_cast<std::uint64_t>(duplicate_group->files.size());
            UpdateStatistics([&](ScanStatistics& statistics) {
                ++statistics.confirmed_duplicate_groups;
                statistics.confirmed_duplicate_files = detail::SaturatingAdd(
                    statistics.confirmed_duplicate_files,
                    file_count);
                statistics.logical_duplicate_bytes = detail::SaturatingAdd(
                    statistics.logical_duplicate_bytes,
                    SaturatingMultiply(duplicate_group->file_size, file_count));
            });
        }
        Publish(ScanEventKind::DuplicateConfirmed, {}, std::move(duplicate_group));
    };

    if (options_.verification_mode == VerificationMode::MetadataOnly) {
        std::map<std::wstring, std::vector<FileMetadata>> metadata_buckets;
        const bool metadata_read = group.ForEachFile(
            [&](const FileMetadata& candidate) {
                if (!WaitForWorkerPermission(stop_token)) {
                    return false;
                }
                metadata_buckets[BucketKey(L"", candidate, options_.require_matching_file_names)].push_back(candidate);
                return true;
            },
            error);
        if (!metadata_read) {
            return false;
        }
        for (auto& [key, candidates] : metadata_buckets) {
            (void)key;
            if (candidates.size() < 2U) {
                continue;
            }
            const std::uint64_t count = static_cast<std::uint64_t>(candidates.size());
            UpdateStatistics([&](ScanStatistics& statistics) {
                ++statistics.metadata_candidate_groups;
                statistics.metadata_candidate_files = detail::SaturatingAdd(statistics.metadata_candidate_files, count);
            });
            publish_group(std::move(candidates), {}, DuplicateVerification::SameSizeCandidate, {}, false);
        }
        mark_group_completed();
        return true;
    }

    SampleHasher sample_hasher;
    FullFileHasher full_hasher;
    ByteComparator byte_comparator;
    const auto compare_candidates = [this, &byte_comparator, stop_token](
                                        const FileMetadata& first,
                                        const FileIdentity* first_identity,
                                        const FileMetadata& second,
                                        const FileIdentity* second_identity)
        -> std::optional<ByteComparisonResult> {
        if (!WaitForWorkerPermission(stop_token)) {
            return std::nullopt;
        }
        UpdateStatistics([&](ScanStatistics& statistics) {
            statistics.current_path = second.path;
            statistics.current_file_bytes_read = 0U;
            statistics.current_file_total_bytes = second.size;
            ++statistics.byte_comparison_attempts;
        });
        const auto report_progress = [this, stop_token](
                                         const std::uint64_t bytes_compared,
                                         const std::uint64_t total_bytes) {
            if (!WaitForWorkerPermission(stop_token)) {
                return false;
            }
            UpdateStatistics([&](ScanStatistics& statistics) {
                statistics.current_file_bytes_read = bytes_compared;
                statistics.current_file_total_bytes = total_bytes;
            });
            PublishProgressIfDue();
            return !stop_token.stop_requested();
        };
        ByteComparisonResult comparison = first_identity != nullptr && second_identity != nullptr
            ? byte_comparator.Compare(
                  first,
                  *first_identity,
                  second,
                  *second_identity,
                  stop_token,
                  report_progress)
            : byte_comparator.Compare(first, second, stop_token, report_progress);
        if (stop_token.stop_requested()) {
            return std::nullopt;
        }
        UpdateStatistics([&](ScanStatistics& statistics) {
            statistics.byte_comparison_bytes = detail::SaturatingAdd(
                statistics.byte_comparison_bytes,
                comparison.bytes_compared);
        });
        if (!comparison.Succeeded()) {
            UpdateStatistics([](ScanStatistics& statistics) {
                ++statistics.byte_comparison_failures;
            });
            const std::filesystem::path& error_path =
                comparison.failed_side == ByteComparisonFailedSide::First
                    ? first.path
                    : second.path;
            Publish(
                ScanEventKind::FileError,
                DescribeByteComparisonFailure(comparison),
                {},
                error_path);
        }
        return comparison;
    };
    std::map<std::wstring, std::vector<FileMetadata>> direct_byte_buckets;
    std::map<std::wstring, std::vector<SampleCandidate>> sample_buckets;
    const bool samples_read = group.ForEachFile(
        [&](const FileMetadata& candidate) {
            if (!WaitForWorkerPermission(stop_token)) {
                return false;
            }
            UpdateStatistics([&](ScanStatistics& statistics) {
                statistics.current_path = candidate.path;
                statistics.current_file_bytes_read = 0U;
                statistics.current_file_total_bytes = candidate.size;
            });
            if (options_.verification_mode == VerificationMode::ByteForByte) {
                const std::uint64_t full_read_threshold = StorageClassifier::FullReadThreshold(
                    StorageClassifier::Classify(candidate.path));
                if (candidate.size <= full_read_threshold) {
                    direct_byte_buckets[BucketKey(
                        L"",
                        candidate,
                        options_.require_matching_file_names)]
                        .push_back(candidate);
                    return true;
                }
            }
            const SampleHashResult sample = sample_hasher.Hash(candidate, stop_token);
            if (stop_token.stop_requested()) {
                return false;
            }
            if (!sample.Succeeded()) {
                UpdateStatistics([](ScanStatistics& statistics) {
                    ++statistics.sample_failures;
                });
                Publish(ScanEventKind::FileError, DescribeSampleFailure(sample), {}, candidate.path);
                return true;
            }
            UpdateStatistics([&](ScanStatistics& statistics) {
                ++statistics.sample_files_hashed;
                statistics.sample_bytes_read = detail::SaturatingAdd(statistics.sample_bytes_read, sample.bytes_read);
                statistics.current_file_bytes_read = sample.bytes_read;
            });
            sample_buckets[BucketKey(
                sample.fingerprint.ToHex(),
                candidate,
                options_.require_matching_file_names)]
                .push_back({candidate, sample.fingerprint, sample.coverage, sample.final_identity});
            PublishProgressIfDue();
            return true;
        },
        error);
    if (!samples_read) {
        return false;
    }

    if (options_.verification_mode == VerificationMode::ByteForByte) {
        for (const auto& [direct_key, direct_candidates] : direct_byte_buckets) {
            (void)direct_key;
            if (direct_candidates.size() < 2U) {
                continue;
            }
            std::vector<DirectByteBucket> byte_equal_buckets;
            for (const FileMetadata& candidate : direct_candidates) {
                bool candidate_failed{};
                bool candidate_matched{};
                for (std::size_t bucket_index = 0U; bucket_index < byte_equal_buckets.size();) {
                    auto& byte_equal_candidates = byte_equal_buckets[bucket_index];
                    const FileMetadata& representative = byte_equal_candidates.files.front();
                    const std::optional<ByteComparisonResult> comparison = compare_candidates(
                        representative,
                        nullptr,
                        candidate,
                        nullptr);
                    if (!comparison.has_value()) {
                        return false;
                    }
                    if (!comparison->Succeeded()) {
                        if (comparison->failed_side == ByteComparisonFailedSide::First) {
                            byte_equal_candidates.files.erase(byte_equal_candidates.files.begin());
                            if (!byte_equal_candidates.verified_identities.empty()) {
                                byte_equal_candidates.verified_identities.erase(
                                    byte_equal_candidates.verified_identities.begin());
                            }
                            if (byte_equal_candidates.files.empty()) {
                                byte_equal_buckets.erase(
                                    byte_equal_buckets.begin() + static_cast<std::ptrdiff_t>(bucket_index));
                            }
                            continue;
                        }
                        candidate_failed = true;
                        break;
                    }
                    if (comparison->contents_equal) {
                        if (byte_equal_candidates.verified_identities.empty()) {
                            byte_equal_candidates.verified_identities.push_back(
                                comparison->first_final_identity);
                        } else {
                            byte_equal_candidates.verified_identities.front() =
                                comparison->first_final_identity;
                        }
                        byte_equal_candidates.files.push_back(candidate);
                        byte_equal_candidates.verified_identities.push_back(
                            comparison->second_final_identity);
                        candidate_matched = true;
                        break;
                    }
                    ++bucket_index;
                }
                if (!candidate_failed && !candidate_matched) {
                    byte_equal_buckets.push_back({{candidate}, {}});
                }
            }
            for (auto& byte_equal_candidates : byte_equal_buckets) {
                if (byte_equal_candidates.files.size() < 2U) {
                    UpdateStatistics([&](ScanStatistics& statistics) {
                        statistics.byte_comparison_rejected_candidates = detail::SaturatingAdd(
                            statistics.byte_comparison_rejected_candidates,
                            static_cast<std::uint64_t>(byte_equal_candidates.files.size()));
                    });
                    continue;
                }
                publish_group(
                    std::move(byte_equal_candidates.files),
                    std::move(byte_equal_candidates.verified_identities),
                    DuplicateVerification::ByteForByte,
                    {},
                    true);
            }
        }
    }

    for (const auto& [sample_fingerprint, sample_candidates] : sample_buckets) {
        (void)sample_fingerprint;
        if (sample_candidates.size() < 2U) {
            UpdateStatistics([&](ScanStatistics& statistics) {
                statistics.sample_rejected_candidates = detail::SaturatingAdd(
                    statistics.sample_rejected_candidates,
                    static_cast<std::uint64_t>(sample_candidates.size()));
            });
            continue;
        }

        const std::uint64_t sample_count = static_cast<std::uint64_t>(sample_candidates.size());
        UpdateStatistics([&](ScanStatistics& statistics) {
            ++statistics.sample_matched_groups;
            statistics.sample_matched_candidates = detail::SaturatingAdd(
                statistics.sample_matched_candidates,
                sample_count);
        });
        if (options_.verification_mode == VerificationMode::SampleHashOnly) {
            std::vector<FileMetadata> files;
            std::vector<FileIdentity> verified_identities;
            files.reserve(sample_candidates.size());
            verified_identities.reserve(sample_candidates.size());
            for (const SampleCandidate& candidate : sample_candidates) {
                files.push_back(candidate.metadata);
                verified_identities.push_back(candidate.full_identity);
            }
            const bool all_full_coverage = std::all_of(
                sample_candidates.begin(),
                sample_candidates.end(),
                [](const SampleCandidate& candidate) {
                    return candidate.coverage == HashCoverage::Full;
                });
            FullHashValue full_hash{};
            if (all_full_coverage) {
                full_hash.bytes = sample_candidates.front().fingerprint.bytes;
            }
            publish_group(
                std::move(files),
                all_full_coverage ? std::move(verified_identities) : std::vector<FileIdentity>{},
                all_full_coverage ? DuplicateVerification::FullBlake3
                                  : DuplicateVerification::SampleHashCandidate,
                full_hash,
                all_full_coverage);
            continue;
        }

        if (options_.verification_mode == VerificationMode::ByteForByte) {
            std::vector<std::vector<SampleCandidate>> byte_equal_buckets;
            for (const SampleCandidate& candidate : sample_candidates) {
                bool candidate_failed{};
                bool candidate_matched{};
                for (std::size_t bucket_index = 0U; bucket_index < byte_equal_buckets.size();) {
                    auto& byte_equal_candidates = byte_equal_buckets[bucket_index];
                    SampleCandidate& representative = byte_equal_candidates.front();
                    const std::optional<ByteComparisonResult> comparison = compare_candidates(
                        representative.metadata,
                        &representative.full_identity,
                        candidate.metadata,
                        &candidate.full_identity);
                    if (!comparison.has_value()) {
                        return false;
                    }
                    if (!comparison->Succeeded()) {
                        if (comparison->failed_side == ByteComparisonFailedSide::First) {
                            byte_equal_candidates.erase(byte_equal_candidates.begin());
                            if (byte_equal_candidates.empty()) {
                                byte_equal_buckets.erase(
                                    byte_equal_buckets.begin() + static_cast<std::ptrdiff_t>(bucket_index));
                            }
                            continue;
                        }
                        candidate_failed = true;
                        break;
                    }
                    if (comparison->contents_equal) {
                        representative.full_identity = comparison->first_final_identity;
                        SampleCandidate matched = candidate;
                        matched.full_identity = comparison->second_final_identity;
                        byte_equal_candidates.push_back(std::move(matched));
                        candidate_matched = true;
                        break;
                    }
                    ++bucket_index;
                }
                if (!candidate_failed && !candidate_matched) {
                    byte_equal_buckets.push_back({candidate});
                }
            }
            for (auto& byte_equal_candidates : byte_equal_buckets) {
                if (byte_equal_candidates.size() < 2U) {
                    UpdateStatistics([&](ScanStatistics& statistics) {
                        statistics.byte_comparison_rejected_candidates = detail::SaturatingAdd(
                            statistics.byte_comparison_rejected_candidates,
                            static_cast<std::uint64_t>(byte_equal_candidates.size()));
                    });
                    continue;
                }
                std::vector<FileMetadata> files;
                std::vector<FileIdentity> verified_identities;
                files.reserve(byte_equal_candidates.size());
                verified_identities.reserve(byte_equal_candidates.size());
                for (const SampleCandidate& candidate : byte_equal_candidates) {
                    files.push_back(candidate.metadata);
                    verified_identities.push_back(candidate.full_identity);
                }
                publish_group(
                    std::move(files),
                    std::move(verified_identities),
                    DuplicateVerification::ByteForByte,
                    {},
                    true);
            }
            continue;
        }

        std::map<std::wstring, std::vector<VerifiedCandidate>> full_hash_buckets;
        for (const SampleCandidate& candidate : sample_candidates) {
            if (!WaitForWorkerPermission(stop_token)) {
                return false;
            }
            UpdateStatistics([&](ScanStatistics& statistics) {
                statistics.current_path = candidate.metadata.path;
                statistics.current_file_bytes_read = 0U;
                statistics.current_file_total_bytes = candidate.metadata.size;
            });

            FullHashValue full_fingerprint{};
            FileIdentity full_identity{};
            if (candidate.coverage == HashCoverage::Full) {
                full_fingerprint.bytes = candidate.fingerprint.bytes;
                full_identity = candidate.full_identity;
                UpdateStatistics([](ScanStatistics& statistics) {
                    ++statistics.full_hash_reused;
                });
            } else {
                const FullHashResult full_hash = full_hasher.Hash(
                    candidate.metadata,
                    stop_token,
                    [&](const std::uint64_t bytes_read, const std::uint64_t total_bytes) {
                        if (!WaitForWorkerPermission(stop_token)) {
                            return false;
                        }
                        UpdateStatistics([&](ScanStatistics& statistics) {
                            statistics.current_file_bytes_read = bytes_read;
                            statistics.current_file_total_bytes = total_bytes;
                        });
                        PublishProgressIfDue();
                        return !stop_token.stop_requested();
                    });
                if (stop_token.stop_requested()) {
                    return false;
                }
                if (!full_hash.Succeeded()) {
                    UpdateStatistics([](ScanStatistics& statistics) {
                        ++statistics.full_hash_failures;
                    });
                    Publish(
                        ScanEventKind::FileError,
                        DescribeFullHashFailure(full_hash),
                        {},
                        candidate.metadata.path);
                    continue;
                }
                full_fingerprint = full_hash.fingerprint;
                full_identity = full_hash.final_identity;
                UpdateStatistics([&](ScanStatistics& statistics) {
                    ++statistics.full_hash_files_hashed;
                    statistics.full_hash_bytes_read = detail::SaturatingAdd(
                        statistics.full_hash_bytes_read,
                        full_hash.bytes_read);
                    statistics.current_file_bytes_read = full_hash.bytes_read;
                });
            }
            full_hash_buckets[full_fingerprint.ToHex()].push_back({
                candidate.metadata,
                full_fingerprint,
                full_identity});
        }

        for (const auto& [full_hash_key, verified_candidates] : full_hash_buckets) {
            (void)full_hash_key;
            if (verified_candidates.size() < 2U) {
                UpdateStatistics([&](ScanStatistics& statistics) {
                    statistics.full_hash_rejected_candidates = detail::SaturatingAdd(
                        statistics.full_hash_rejected_candidates,
                        static_cast<std::uint64_t>(verified_candidates.size()));
                });
                continue;
            }

            std::vector<FileMetadata> files;
            std::vector<FileIdentity> verified_identities;
            files.reserve(verified_candidates.size());
            verified_identities.reserve(verified_candidates.size());
            for (const VerifiedCandidate& candidate : verified_candidates) {
                files.push_back(candidate.metadata);
                verified_identities.push_back(candidate.full_identity);
            }
            publish_group(
                std::move(files),
                std::move(verified_identities),
                DuplicateVerification::FullBlake3,
                verified_candidates.front().fingerprint,
                true);
        }
    }

    mark_group_completed();
    return true;
}

bool ScanSession::WaitForWorkerPermission(const std::stop_token stop_token) {
    bool publish_paused{};
    {
        std::unique_lock lock(mutex_);
        if (stop_token.stop_requested()) {
            return false;
        }
        if (!pause_requested_) {
            return true;
        }
        if (state_ != ScanState::Paused) {
            state_before_pause_ = state_;
            state_ = ScanState::Paused;
            state_message_ = Text(TextId::CoreScanPaused);
            QueueEventLocked(ScanEventKind::StateChanged, state_message_);
            publish_paused = true;
        }
    }
    if (publish_paused) {
        DispatchEvents();
    }

    std::unique_lock lock(mutex_);
    const bool resumed = pause_condition_.wait(lock, stop_token, [this] {
        return !pause_requested_;
    });
    if (!resumed || stop_token.stop_requested()) {
        return false;
    }
    return true;
}

void ScanSession::SetState(
    const ScanState state,
    std::wstring message,
    const ScanEventKind kind) {
    {
        std::scoped_lock lock(mutex_);
        ScanState target_state = state;
        ScanEventKind target_kind = kind;
        if (state_ == ScanState::Cancelling &&
            (target_state == ScanState::Completed || target_state == ScanState::Failed)) {
            target_state = ScanState::Cancelled;
            target_kind = ScanEventKind::Completed;
            message = Text(TextId::CoreScanStopped);
        }
        if (state_ == target_state && state_message_ == message) {
            return;
        }
        if (!CanTransition(state_, target_state)) {
            return;
        }
        state_ = target_state;
        state_message_ = message;
        QueueEventLocked(target_kind, std::move(message));
    }
    DispatchEvents();
}

void ScanSession::Publish(
    const ScanEventKind kind,
    std::wstring message,
    std::shared_ptr<const DuplicateGroup> duplicate_group,
    std::filesystem::path file_path) {
    {
        std::scoped_lock lock(mutex_);
        QueueEventLocked(
            kind,
            std::move(message),
            std::move(duplicate_group),
            std::move(file_path));
    }
    DispatchEvents();
}

void ScanSession::PublishProgressIfDue(const bool force) {
    const auto now = std::chrono::steady_clock::now();
    if (!force && last_progress_publish_.time_since_epoch().count() != 0 &&
        now - last_progress_publish_ < std::chrono::milliseconds(125)) {
        return;
    }
    last_progress_publish_ = now;
    Publish(ScanEventKind::Progress);
}

void ScanSession::UpdateStatistics(const std::function<void(ScanStatistics&)>& update) {
    std::scoped_lock lock(mutex_);
    update(statistics_);
}

void ScanSession::Fail(std::wstring message) {
    if (state() == ScanState::Cancelling) {
        SetState(
            ScanState::Cancelled,
            Text(TextId::CoreScanStopped),
            ScanEventKind::Completed);
        return;
    }
    if (message.empty()) {
        message = Text(TextId::CoreScanFailedFallback);
    }
    SetState(ScanState::Failed, std::move(message), ScanEventKind::Failed);
}

ScanSession::PendingEvent ScanSession::MakeEventLocked(
    const ScanEventKind kind,
    std::wstring message,
    std::shared_ptr<const DuplicateGroup> duplicate_group,
    std::filesystem::path file_path) const {
    PendingEvent pending{};
    pending.sink = event_sink_;
    pending.event.kind = kind;
    pending.event.state = state_;
    pending.event.statistics = statistics_;
    pending.event.duplicate_group = std::move(duplicate_group);
    pending.event.file_path = std::move(file_path);
    pending.event.message = std::move(message);
    return pending;
}

void ScanSession::QueueEventLocked(
    const ScanEventKind kind,
    std::wstring message,
    std::shared_ptr<const DuplicateGroup> duplicate_group,
    std::filesystem::path file_path) {
    pending_events_.push_back(MakeEventLocked(
        kind,
        std::move(message),
        std::move(duplicate_group),
        std::move(file_path)));
}

void ScanSession::DispatchEvents() {
    {
        std::scoped_lock lock(mutex_);
        if (dispatching_events_) {
            return;
        }
        dispatching_events_ = true;
    }

    for (;;) {
        PendingEvent pending{};
        {
            std::scoped_lock lock(mutex_);
            if (pending_events_.empty()) {
                dispatching_events_ = false;
                return;
            }
            pending = std::move(pending_events_.front());
            pending_events_.pop_front();
        }

        if (!pending.sink) {
            continue;
        }
        try {
            pending.sink(pending.event);
        } catch (...) {
            std::scoped_lock lock(mutex_);
            dispatching_events_ = false;
            throw;
        }
    }
}

} // namespace everytwins
