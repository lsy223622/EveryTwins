#include "everytwins/everything_client.h"
#include "everytwins/full_hasher.h"
#include "everytwins/sample_hasher.h"
#include "everytwins/size_candidate_group.h"

#include <algorithm>
#include <cwctype>
#include <exception>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

enum class HashMode {
    SampleOnly,
    Full,
};

struct CommandLine final {
    everytwins::QueryOptions query_options{};
    std::optional<std::size_t> limit{};
    std::size_t max_in_memory_group_entries{4096U};
    HashMode hash_mode{HashMode::Full};
    bool metadata_only{};
    bool show_help{};
};

struct SampleCandidate final {
    everytwins::FileMetadata metadata{};
    everytwins::SampleHashValue fingerprint{};
    everytwins::HashCoverage coverage{everytwins::HashCoverage::Sampled};
};

void PrintUsage() {
    std::wcout <<
        L"EveryTwins BLAKE3 duplicate verifier\n\n"
        L"Usage:\n"
        L"  everytwins_cli [options]\n\n"
        L"Options:\n"
        L"  --min-size <bytes|KiB|MiB|GiB|TiB>  Minimum file size (default: 1 MiB)\n"
        L"  --include <directory>                Include a directory; repeatable\n"
        L"  --exclude <directory>                Exclude a directory; repeatable\n"
        L"  --ascending                          Enumerate smaller candidate groups first\n"
        L"  --limit <count>                      Stop after this many emitted size groups\n"
        L"  --max-group-entries <count>          Metadata entries retained per group (default: 4096)\n"
        L"  --sample-only                       Report sample matches without full verification\n"
        L"  --metadata-only                     Skip sample reads and print metadata only\n"
        L"  --help                               Show this help\n\n"
        L"The prototype requires a locally running Everything 1.5 instance. It only\n"
        L"uses indexed candidates from fixed NTFS/ReFS volumes. By default it uses\n"
        L"BLAKE3-256 for both stages. Small files are read once and their full\n"
        L"digest is reused; large files use five-point samples before full verification.\n"
        L"--sample-only reports large-file matches as sample matches; it does not delete\n"
        L"or recursively scan.\n";
}

std::wstring LowerAscii(std::wstring value) {
    std::transform(
        value.begin(),
        value.end(),
        value.begin(),
        [](const wchar_t character) { return static_cast<wchar_t>(std::towlower(character)); });
    return value;
}

bool ParseUnsigned(const std::wstring& text, std::uint64_t& value) {
    if (text.empty() ||
        !std::all_of(text.begin(), text.end(), [](const wchar_t character) {
            return std::iswdigit(character) != 0;
        })) {
        return false;
    }

    std::size_t parsed = 0;
    try {
        const auto parsed_value = std::stoull(text, &parsed, 10);
        if (parsed != text.size()) {
            return false;
        }
        value = parsed_value;
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

bool ParseSize(const std::wstring& text, std::uint64_t& value) {
    std::size_t suffix_start = 0;
    while (suffix_start < text.size() && std::iswdigit(text[suffix_start]) != 0) {
        ++suffix_start;
    }

    std::uint64_t base{};
    if (!ParseUnsigned(text.substr(0, suffix_start), base)) {
        return false;
    }

    const std::wstring suffix = LowerAscii(text.substr(suffix_start));
    std::uint64_t multiplier = 1;
    if (suffix.empty() || suffix == L"b") {
        multiplier = 1;
    } else if (suffix == L"kib") {
        multiplier = 1024ULL;
    } else if (suffix == L"mib") {
        multiplier = 1024ULL * 1024ULL;
    } else if (suffix == L"gib") {
        multiplier = 1024ULL * 1024ULL * 1024ULL;
    } else if (suffix == L"tib") {
        multiplier = 1024ULL * 1024ULL * 1024ULL * 1024ULL;
    } else {
        return false;
    }

    if (base > std::numeric_limits<std::uint64_t>::max() / multiplier) {
        return false;
    }

    value = base * multiplier;
    return true;
}

bool ParseCommandLine(const int argc, wchar_t* argv[], CommandLine& command_line, std::wstring& error) {
    for (int index = 1; index < argc; ++index) {
        const std::wstring_view argument(argv[index]);
        if (argument == L"--help") {
            command_line.show_help = true;
            continue;
        }

        if (argument == L"--ascending") {
            command_line.query_options.scan_order = everytwins::ScanOrder::SizeAscending;
            continue;
        }

        if (argument == L"--metadata-only") {
            command_line.metadata_only = true;
            continue;
        }

        if (argument == L"--sample-only") {
            command_line.hash_mode = HashMode::SampleOnly;
            continue;
        }

        if (argument != L"--min-size" && argument != L"--include" && argument != L"--exclude" &&
            argument != L"--limit" && argument != L"--max-group-entries") {
            error = L"Unknown option: " + std::wstring(argument);
            return false;
        }

        if (++index >= argc) {
            error = L"Missing value for " + std::wstring(argument);
            return false;
        }

        const std::wstring value(argv[index]);
        if (argument == L"--min-size") {
            if (!ParseSize(value, command_line.query_options.minimum_size_bytes)) {
                error = L"Invalid --min-size value: " + value;
                return false;
            }
        } else if (argument == L"--include") {
            if (value.empty()) {
                error = L"--include cannot be empty.";
                return false;
            }
            command_line.query_options.include_paths.emplace_back(value);
        } else if (argument == L"--exclude") {
            if (value.empty()) {
                error = L"--exclude cannot be empty.";
                return false;
            }
            command_line.query_options.exclude_paths.emplace_back(value);
        } else if (argument == L"--limit") {
            std::uint64_t parsed_limit{};
            if (!ParseUnsigned(value, parsed_limit) ||
                parsed_limit == 0U || parsed_limit > std::numeric_limits<std::size_t>::max()) {
                error = L"Invalid --limit value: " + value;
                return false;
            }
            command_line.limit = static_cast<std::size_t>(parsed_limit);
        } else {
            std::uint64_t parsed_limit{};
            if (!ParseUnsigned(value, parsed_limit) ||
                parsed_limit == 0U || parsed_limit > std::numeric_limits<std::size_t>::max()) {
                error = L"Invalid --max-group-entries value: " + value;
                return false;
            }
            command_line.max_in_memory_group_entries = static_cast<std::size_t>(parsed_limit);
        }
    }

    return true;
}

void PrintError(const everytwins::EverythingError& error) {
    std::wcerr << L"Error: " << error.message;
    if (error.sdk_error != 0U) {
        std::wcerr << L" (Everything SDK error " << error.sdk_error << L")";
    }
    std::wcerr << L'\n';
}

void PrintGroupingError(const everytwins::GroupingError& error) {
    std::wcerr << L"Error: " << error.message << L'\n';
}

const wchar_t* SampleStatusName(const everytwins::SampleHashStatus status) {
    switch (status) {
    case everytwins::SampleHashStatus::Success:
        return L"success";
    case everytwins::SampleHashStatus::InvalidOptions:
        return L"invalid options";
    case everytwins::SampleHashStatus::Unavailable:
        return L"unavailable";
    case everytwins::SampleHashStatus::AccessDenied:
        return L"access denied";
    case everytwins::SampleHashStatus::UnsupportedFile:
        return L"unsupported file";
    case everytwins::SampleHashStatus::ChangedDuringScan:
        return L"changed during scan";
    case everytwins::SampleHashStatus::Cancelled:
        return L"cancelled";
    case everytwins::SampleHashStatus::IoError:
        return L"I/O error";
    }
    return L"unknown";
}

const wchar_t* FullHashStatusName(const everytwins::FullHashStatus status) {
    switch (status) {
    case everytwins::FullHashStatus::Success:
        return L"success";
    case everytwins::FullHashStatus::InvalidOptions:
        return L"invalid options";
    case everytwins::FullHashStatus::Unavailable:
        return L"unavailable";
    case everytwins::FullHashStatus::AccessDenied:
        return L"access denied";
    case everytwins::FullHashStatus::UnsupportedFile:
        return L"unsupported file";
    case everytwins::FullHashStatus::ChangedDuringScan:
        return L"changed during scan";
    case everytwins::FullHashStatus::Cancelled:
        return L"cancelled";
    case everytwins::FullHashStatus::IoError:
        return L"I/O error";
    }
    return L"unknown";
}

std::wstring FormatByteCount(const std::uint64_t bytes) {
    constexpr std::wstring_view units[] = {L"bytes", L"KiB", L"MiB", L"GiB", L"TiB"};
    constexpr std::size_t unit_count = sizeof(units) / sizeof(units[0]);
    long double value = static_cast<long double>(bytes);
    std::size_t unit_index{};
    while (value >= 1024.0L && unit_index + 1U < unit_count) {
        value /= 1024.0L;
        ++unit_index;
    }

    std::wostringstream output;
    if (unit_index == 0U) {
        output << bytes << L' ' << units[unit_index];
    } else {
        output << std::fixed << std::setprecision(2) << value << L' ' << units[unit_index]
               << L" (" << bytes << L" bytes)";
    }
    return output.str();
}

std::wstring EscapePathForOutput(const std::filesystem::path& path) {
    constexpr wchar_t digits[] = L"0123456789abcdef";
    std::wstring output;
    const std::wstring native = path.native();
    output.reserve(native.size());
    for (const wchar_t character : native) {
        const std::uint32_t code = static_cast<std::uint32_t>(character);
        if (code >= 0x20U && code <= 0x7eU) {
            output.push_back(character);
            continue;
        }

        output += L"\\u";
        output.push_back(digits[(code >> 12U) & 0x0fU]);
        output.push_back(digits[(code >> 8U) & 0x0fU]);
        output.push_back(digits[(code >> 4U) & 0x0fU]);
        output.push_back(digits[code & 0x0fU]);
    }
    return output;
}

} // namespace

int wmain(const int argc, wchar_t* argv[]) {
    CommandLine command_line{};
    std::wstring parse_error;
    if (!ParseCommandLine(argc, argv, command_line, parse_error)) {
        std::wcerr << L"Error: " << parse_error << L"\n\n";
        PrintUsage();
        return 2;
    }

    if (command_line.show_help) {
        PrintUsage();
        return 0;
    }

    everytwins::EverythingClient client;
    everytwins::EverythingCapabilities capabilities{};
    everytwins::EverythingError error{};
    if (!client.Connect(capabilities, error)) {
        PrintError(error);
        return 1;
    }

    std::wcout << L"Connected to Everything " << capabilities.version.ToString() << L"\n"
               << L"Fast size sort: " << (capabilities.supports_fast_size_sort ? L"yes" : L"no")
               << L"\n";

    everytwins::GroupingError grouping_error{};
    const auto temporary_storage = everytwins::SessionTemporaryStorage::Create({}, grouping_error);
    if (!temporary_storage) {
        PrintGroupingError(grouping_error);
        return 1;
    }

    everytwins::GroupingOptions grouping_options{};
    grouping_options.scan_order = command_line.query_options.scan_order;
    grouping_options.max_in_memory_group_entries = command_line.max_in_memory_group_entries;
    grouping_options.temporary_storage = temporary_storage;
    everytwins::SizeCandidateGroupBuilder group_builder(std::move(grouping_options));

    everytwins::QueryStatistics statistics{};
    everytwins::GroupingStatistics grouping_statistics{};
    everytwins::SampleHasher sample_hasher;
    everytwins::FullFileHasher full_hasher;
    std::uint64_t sample_success_count{};
    std::uint64_t sample_failure_count{};
    std::uint64_t sample_rejected_count{};
    std::uint64_t sample_matched_count{};
    std::uint64_t sample_matched_group_count{};
    std::uint64_t sample_bytes_read{};
    std::uint64_t sample_full_coverage_count{};
    std::uint64_t full_hash_attempt_count{};
    std::uint64_t full_hash_success_count{};
    std::uint64_t full_hash_reused_count{};
    std::uint64_t full_hash_failure_count{};
    std::uint64_t full_hash_rejected_count{};
    std::uint64_t full_hash_matched_count{};
    std::uint64_t full_hash_matched_group_count{};
    std::uint64_t full_hash_bytes_read{};
    std::size_t emitted_group_count{};
    bool group_callback_failed{};
    bool group_callback_stopped{};
    const auto on_group = [&](const everytwins::SizeCandidateGroup& group) {
        everytwins::GroupingError iteration_error{};
        std::map<std::wstring, std::vector<SampleCandidate>> sample_buckets;
        std::uint64_t group_sample_failure_count{};
        std::wcout << L"\n[Size group " << (emitted_group_count + 1U) << L"] "
                   << FormatByteCount(group.size()) << L", " << group.file_count() << L" file(s)"
                   << (group.is_spilled() ? L" [metadata spooled]" : L"") << L"\n";
        const bool read_succeeded = group.ForEachFile(
            [&](const everytwins::FileMetadata& candidate) {
                std::wcout << L"  " << EscapePathForOutput(candidate.path);
                if (command_line.metadata_only) {
                    std::wcout << L'\n';
                    return true;
                }

                const everytwins::SampleHashResult sample = sample_hasher.Hash(candidate);
                if (!sample.Succeeded()) {
                    ++sample_failure_count;
                    ++group_sample_failure_count;
                    std::wcout << L" [sample " << SampleStatusName(sample.status) << L"]\n";
                    if (!sample.message.empty()) {
                        std::wcout << L"    " << sample.message << L'\n';
                    }
                    return true;
                }

                ++sample_success_count;
                sample_bytes_read += sample.bytes_read;
                if (sample.coverage == everytwins::HashCoverage::Full) {
                    ++sample_full_coverage_count;
                    std::wcout << L" [full BLAKE3 " << sample.bytes_read << L" bytes; coverage=Full]\n";
                } else {
                    std::wcout << L" [sampled " << sample.bytes_read << L" bytes; coverage=Sampled]\n";
                }
                sample_buckets[sample.fingerprint.ToHex()].push_back({
                    candidate,
                    sample.fingerprint,
                    sample.coverage});
                return true;
            },
            iteration_error);
        if (!read_succeeded) {
            if (iteration_error.code != everytwins::GroupingErrorCode::None) {
                grouping_error = std::move(iteration_error);
            } else {
                grouping_error.code = everytwins::GroupingErrorCode::TemporaryStorageFailure;
                grouping_error.message = L"Size-group output stopped unexpectedly.";
            }
            group_callback_failed = true;
            return false;
        }

        if (!command_line.metadata_only) {
            std::uint64_t group_sample_rejected_count{};
            std::uint64_t group_sample_matched_count{};
            std::uint64_t group_sample_matched_group_count{};
            for (const auto& [fingerprint, candidates] : sample_buckets) {
                if (candidates.size() < 2U) {
                    group_sample_rejected_count += candidates.size();
                    continue;
                }

                ++group_sample_matched_group_count;
                group_sample_matched_count += candidates.size();
                const bool all_full_coverage = std::all_of(
                    candidates.begin(),
                    candidates.end(),
                    [](const SampleCandidate& candidate) {
                        return candidate.coverage == everytwins::HashCoverage::Full;
                    });

                if (command_line.hash_mode == HashMode::SampleOnly) {
                    if (all_full_coverage) {
                        std::wcout << L"  CONTENT MATCHED (full BLAKE3 coverage): " << fingerprint
                                   << L" x " << candidates.size() << L"\n";
                    } else {
                        std::wcout << L"  Sample matched (candidate only): " << fingerprint
                                   << L" x " << candidates.size() << L"\n";
                    }
                    continue;
                }

                std::wcout << L"  Sample matched (candidate only): " << fingerprint
                           << L" x " << candidates.size() << L"; full verification follows\n";
                std::map<std::wstring, std::uint64_t> full_hash_buckets;
                std::uint64_t group_full_hash_failure_count{};
                for (const SampleCandidate& candidate : candidates) {
                    std::wcout << L"    " << EscapePathForOutput(candidate.metadata.path);
                    everytwins::FullHashValue full_fingerprint{};
                    if (candidate.coverage == everytwins::HashCoverage::Full) {
                        full_fingerprint.bytes = candidate.fingerprint.bytes;
                        ++full_hash_success_count;
                        ++full_hash_reused_count;
                        std::wcout << L" [full-hash reused; no second read]\n";
                    } else {
                        ++full_hash_attempt_count;
                        const everytwins::FullHashResult full_hash = full_hasher.Hash(candidate.metadata);
                        if (!full_hash.Succeeded()) {
                            ++full_hash_failure_count;
                            ++group_full_hash_failure_count;
                            std::wcout << L" [full " << FullHashStatusName(full_hash.status) << L"]\n";
                            if (!full_hash.message.empty()) {
                                std::wcout << L"      " << full_hash.message << L'\n';
                            }
                            continue;
                        }

                        ++full_hash_success_count;
                        full_hash_bytes_read += full_hash.bytes_read;
                        full_fingerprint = full_hash.fingerprint;
                        std::wcout << L" [full-hashed " << full_hash.bytes_read << L" bytes]\n";
                    }
                    ++full_hash_buckets[full_fingerprint.ToHex()];
                }

                std::uint64_t group_full_hash_rejected_count{};
                std::uint64_t group_full_hash_matched_count{};
                std::uint64_t group_full_hash_matched_group_count{};
                for (const auto& [full_hash, count] : full_hash_buckets) {
                    if (count >= 2U) {
                        ++group_full_hash_matched_group_count;
                        group_full_hash_matched_count += count;
                        std::wcout << L"  DUPLICATE CONFIRMED (BLAKE3): " << full_hash
                                   << L" x " << count << L"\n";
                    } else {
                        group_full_hash_rejected_count += count;
                    }
                }
                full_hash_rejected_count += group_full_hash_rejected_count;
                full_hash_matched_count += group_full_hash_matched_count;
                full_hash_matched_group_count += group_full_hash_matched_group_count;
                std::wcout << L"  Full-hash rejected: " << group_full_hash_rejected_count << L" candidate(s)\n"
                           << L"  Full-hash read failures: " << group_full_hash_failure_count << L" candidate(s)\n"
                           << L"  Confirmed duplicates: " << group_full_hash_matched_count << L" candidate(s) in "
                           << group_full_hash_matched_group_count << L" group(s)\n";
            }
            sample_rejected_count += group_sample_rejected_count;
            sample_matched_count += group_sample_matched_count;
            sample_matched_group_count += group_sample_matched_group_count;
            std::wcout << L"  Sample rejected: " << group_sample_rejected_count << L" candidate(s)\n"
                       << L"  Sample read failures: " << group_sample_failure_count << L" candidate(s)\n"
                       << L"  Sample matched: " << group_sample_matched_count << L" candidate(s) in "
                       << group_sample_matched_group_count << L" group(s)\n";
        }

        ++emitted_group_count;
        if (command_line.limit.has_value() && emitted_group_count >= *command_line.limit) {
            group_callback_stopped = true;
            return false;
        }
        return true;
    };

    const bool succeeded = client.EnumerateSizeDuplicateCandidates(
        command_line.query_options,
        [&](const everytwins::FileMetadata& candidate) {
            const everytwins::GroupingOutcome outcome =
                group_builder.Push(candidate, on_group, grouping_statistics, grouping_error);
            if (outcome == everytwins::GroupingOutcome::Failed) {
                group_callback_failed = true;
                return false;
            }
            if (outcome == everytwins::GroupingOutcome::Stop) {
                group_callback_stopped = true;
                return false;
            }
            return true;
        },
        statistics,
        error);

    if (!succeeded) {
        PrintError(error);
        return 1;
    }
    if (group_callback_failed) {
        PrintGroupingError(grouping_error);
        return 1;
    }
    if (!group_callback_stopped) {
        const everytwins::GroupingOutcome finish_outcome =
            group_builder.Finish(on_group, grouping_statistics, grouping_error);
        if (finish_outcome == everytwins::GroupingOutcome::Failed) {
            PrintGroupingError(grouping_error);
            return 1;
        }
    }

    std::wcout << L"\nQuery: " << statistics.search_expression << L"\n"
               << L"Everything snapshot results: " << statistics.native_result_count << L"\n"
               << L"File results: " << statistics.file_result_count << L"\n"
               << L"Emitted candidates: " << statistics.emitted_candidate_count << L"\n"
               << L"Skipped outside scope: " << statistics.skipped_outside_scope_count << L"\n"
               << L"Skipped Everything root results: " << statistics.skipped_root_result_count << L"\n"
               << L"Skipped reparse points: " << statistics.skipped_reparse_point_count << L"\n"
               << L"Skipped unsupported volumes: " << statistics.skipped_unsupported_volume_count << L"\n"
               << L"Skipped invalid results: " << statistics.skipped_invalid_result_count << L"\n";

    std::wcout << L"\nSize groups received: " << grouping_statistics.source_size_group_count << L"\n"
               << L"Size groups emitted: " << emitted_group_count << L"\n"
               << L"Singleton candidates discarded: " << grouping_statistics.discarded_singleton_count << L"\n"
               << L"Largest size group: " << grouping_statistics.largest_group_entry_count << L" file(s)\n"
               << L"Maximum in-memory group entries: " << grouping_statistics.max_in_memory_group_entry_count << L"\n"
               << L"Groups metadata-spooled: " << grouping_statistics.spilled_group_count << L"\n"
               << L"Metadata entries spooled: " << grouping_statistics.spilled_entry_count << L"\n";

    if (!command_line.metadata_only) {
        std::wcout << L"\nSample candidates read: " << sample_success_count << L"\n"
                   << L"Sample bytes read: " << sample_bytes_read << L"\n"
                   << L"Small files with full coverage: " << sample_full_coverage_count << L"\n"
                   << L"Sample read failures: " << sample_failure_count << L"\n"
                   << L"Sample-rejected candidates: " << sample_rejected_count << L"\n"
                   << L"Sample-matched candidates: " << sample_matched_count << L" in "
                   << sample_matched_group_count << L" group(s)\n";
        if (command_line.hash_mode == HashMode::SampleOnly) {
            std::wcout << L"Mode: sample-only; large-file matches are candidate matches, while full-coverage\n"
                       << L"small-file matches are content matches.\n";
        } else {
            std::wcout << L"\nFull-hash reads: " << full_hash_attempt_count << L"\n"
                       << L"Full-hash successes: " << full_hash_success_count << L"\n"
                       << L"Full-hash results reused without a second read: " << full_hash_reused_count << L"\n"
                       << L"Full-hash bytes read: " << full_hash_bytes_read << L"\n"
                       << L"Full-hash read failures: " << full_hash_failure_count << L"\n"
                       << L"Full-hash-rejected candidates: " << full_hash_rejected_count << L"\n"
                       << L"Confirmed duplicate candidates: " << full_hash_matched_count << L" in "
                       << full_hash_matched_group_count << L" group(s)\n"
                       << L"Confirmed groups use full BLAKE3; strict byte comparison is not implemented.\n";
        }
    }

    if (statistics.callback_stopped) {
        std::wcout << L"Enumeration stopped by --limit.\n";
    }

    return 0;
}
