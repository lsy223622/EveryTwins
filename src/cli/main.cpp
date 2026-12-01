#include "everytwins/everything_client.h"
#include "everytwins/full_hasher.h"
#include "everytwins/localization.h"
#include "everytwins/sample_hasher.h"
#include "everytwins/size_candidate_group.h"

#include <windows.h>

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

void WriteHandleText(const DWORD std_handle_id, const std::wstring_view text) {
    if (text.empty()) {
        return;
    }
    const HANDLE output = GetStdHandle(std_handle_id);
    DWORD console_mode{};
    if (output != INVALID_HANDLE_VALUE && output != nullptr &&
        GetConsoleMode(output, &console_mode) != FALSE) {
        DWORD written{};
        if (WriteConsoleW(
                output,
                text.data(),
                static_cast<DWORD>(text.size()),
                &written,
                nullptr) != FALSE) {
            return;
        }
    }

    DWORD flags = WC_ERR_INVALID_CHARS;
    int utf8_size = WideCharToMultiByte(
        CP_UTF8,
        flags,
        text.data(),
        static_cast<int>(text.size()),
        nullptr,
        0,
        nullptr,
        nullptr);
    if (utf8_size <= 0) {
        flags = 0U;
        utf8_size = WideCharToMultiByte(
            CP_UTF8,
            flags,
            text.data(),
            static_cast<int>(text.size()),
            nullptr,
            0,
            nullptr,
            nullptr);
    }
    if (utf8_size > 0) {
        std::string utf8(static_cast<std::size_t>(utf8_size), '\0');
        WideCharToMultiByte(
            CP_UTF8,
            flags,
            text.data(),
            static_cast<int>(text.size()),
            utf8.data(),
            utf8_size,
            nullptr,
            nullptr);
        if (output != INVALID_HANDLE_VALUE && output != nullptr) {
            DWORD written{};
            if (WriteFile(
                    output,
                    utf8.data(),
                    static_cast<DWORD>(utf8.size()),
                    &written,
                    nullptr) != FALSE) {
                return;
            }
        }
        (std_handle_id == STD_ERROR_HANDLE ? std::cerr : std::cout) << utf8;
        return;
    }
    (std_handle_id == STD_ERROR_HANDLE ? std::wcerr : std::wcout) << text;
}

void WriteStdout(const std::wstring_view text) {
    WriteHandleText(STD_OUTPUT_HANDLE, text);
}

void WriteStderr(const std::wstring_view text) {
    WriteHandleText(STD_ERROR_HANDLE, text);
}

void PrintUsage() {
    WriteStdout(everytwins::Text(everytwins::TextId::CliUsage));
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
            error = everytwins::FormatText(everytwins::TextId::CliUnknownOptionTemplate, {argument});
            return false;
        }

        if (++index >= argc) {
            error = everytwins::FormatText(everytwins::TextId::CliMissingValueTemplate, {argument});
            return false;
        }

        const std::wstring value(argv[index]);
        if (argument == L"--min-size") {
            if (!ParseSize(value, command_line.query_options.minimum_size_bytes)) {
                error = everytwins::FormatText(everytwins::TextId::CliInvalidMinSizeTemplate, {value});
                return false;
            }
        } else if (argument == L"--include") {
            if (value.empty()) {
                error = everytwins::Text(everytwins::TextId::CliIncludeEmpty);
                return false;
            }
            command_line.query_options.include_paths.emplace_back(value);
        } else if (argument == L"--exclude") {
            if (value.empty()) {
                error = everytwins::Text(everytwins::TextId::CliExcludeEmpty);
                return false;
            }
            command_line.query_options.exclude_paths.emplace_back(value);
        } else if (argument == L"--limit") {
            std::uint64_t parsed_limit{};
            if (!ParseUnsigned(value, parsed_limit) ||
                parsed_limit == 0U || parsed_limit > std::numeric_limits<std::size_t>::max()) {
                error = everytwins::FormatText(everytwins::TextId::CliInvalidLimitTemplate, {value});
                return false;
            }
            command_line.limit = static_cast<std::size_t>(parsed_limit);
        } else {
            std::uint64_t parsed_limit{};
            if (!ParseUnsigned(value, parsed_limit) ||
                parsed_limit == 0U || parsed_limit > std::numeric_limits<std::size_t>::max()) {
                error = everytwins::FormatText(
                    everytwins::TextId::CliInvalidMaxGroupEntriesTemplate,
                    {value});
                return false;
            }
            command_line.max_in_memory_group_entries = static_cast<std::size_t>(parsed_limit);
        }
    }

    return true;
}

void PrintError(const everytwins::EverythingError& error) {
    std::wstring line(everytwins::Text(everytwins::TextId::CliErrorPrefix));
    line += error.message;
    if (error.sdk_error != 0U) {
        line += everytwins::FormatText(
            everytwins::TextId::CliSdkErrorTemplate,
            {std::to_wstring(error.sdk_error)});
    }
    line.push_back(L'\n');
    WriteStderr(line);
}

void PrintGroupingError(const everytwins::GroupingError& error) {
    WriteStderr(
        std::wstring(everytwins::Text(everytwins::TextId::CliErrorPrefix)) +
        error.message +
        L"\n");
}

const wchar_t* SampleStatusName(const everytwins::SampleHashStatus status) {
    switch (status) {
    case everytwins::SampleHashStatus::Success:
        return everytwins::Text(everytwins::TextId::CliStatusSuccess);
    case everytwins::SampleHashStatus::InvalidOptions:
        return everytwins::Text(everytwins::TextId::CliStatusInvalidOptions);
    case everytwins::SampleHashStatus::Unavailable:
        return everytwins::Text(everytwins::TextId::CliStatusUnavailable);
    case everytwins::SampleHashStatus::AccessDenied:
        return everytwins::Text(everytwins::TextId::CliStatusAccessDenied);
    case everytwins::SampleHashStatus::UnsupportedFile:
        return everytwins::Text(everytwins::TextId::CliStatusUnsupported);
    case everytwins::SampleHashStatus::ChangedDuringScan:
        return everytwins::Text(everytwins::TextId::CliStatusChanged);
    case everytwins::SampleHashStatus::Cancelled:
        return everytwins::Text(everytwins::TextId::CliStatusCancelled);
    case everytwins::SampleHashStatus::IoError:
        return everytwins::Text(everytwins::TextId::CliStatusIoError);
    }
    return everytwins::Text(everytwins::TextId::CliStatusUnknown);
}

const wchar_t* FullHashStatusName(const everytwins::FullHashStatus status) {
    switch (status) {
    case everytwins::FullHashStatus::Success:
        return everytwins::Text(everytwins::TextId::CliStatusSuccess);
    case everytwins::FullHashStatus::InvalidOptions:
        return everytwins::Text(everytwins::TextId::CliStatusInvalidOptions);
    case everytwins::FullHashStatus::Unavailable:
        return everytwins::Text(everytwins::TextId::CliStatusUnavailable);
    case everytwins::FullHashStatus::AccessDenied:
        return everytwins::Text(everytwins::TextId::CliStatusAccessDenied);
    case everytwins::FullHashStatus::UnsupportedFile:
        return everytwins::Text(everytwins::TextId::CliStatusUnsupported);
    case everytwins::FullHashStatus::ChangedDuringScan:
        return everytwins::Text(everytwins::TextId::CliStatusChanged);
    case everytwins::FullHashStatus::Cancelled:
        return everytwins::Text(everytwins::TextId::CliStatusCancelled);
    case everytwins::FullHashStatus::IoError:
        return everytwins::Text(everytwins::TextId::CliStatusIoError);
    }
    return everytwins::Text(everytwins::TextId::CliStatusUnknown);
}

std::wstring FormatByteCount(const std::uint64_t bytes) {
    const std::wstring_view units[] = {
        everytwins::Text(everytwins::TextId::CliUnitBytes),
        everytwins::Text(everytwins::TextId::GuiUnitKib),
        everytwins::Text(everytwins::TextId::GuiUnitMib),
        everytwins::Text(everytwins::TextId::GuiUnitGib),
        everytwins::Text(everytwins::TextId::GuiUnitTib)};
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
               << L' ' << everytwins::FormatText(
                                  everytwins::TextId::CliByteCountWithBytesTemplate,
                                  {std::to_wstring(bytes)});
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
        WriteStderr(
            std::wstring(everytwins::Text(everytwins::TextId::CliErrorPrefix)) +
            parse_error +
            L"\n\n");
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

    WriteStdout(everytwins::FormatText(
        everytwins::TextId::CliConnectedTemplate,
        {capabilities.version.ToString(),
         capabilities.supports_fast_size_sort
             ? everytwins::Text(everytwins::TextId::CliYes)
             : everytwins::Text(everytwins::TextId::CliNo)}));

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
        WriteStdout(everytwins::FormatText(
            everytwins::TextId::CliSizeGroupTemplate,
            {std::to_wstring(emitted_group_count + 1U),
             FormatByteCount(group.size()),
             std::to_wstring(group.file_count()),
             group.is_spilled()
                 ? everytwins::Text(everytwins::TextId::CliMetadataSpooled)
                 : L""}));
        const bool read_succeeded = group.ForEachFile(
            [&](const everytwins::FileMetadata& candidate) {
                WriteStdout(L"  " + EscapePathForOutput(candidate.path));
                if (command_line.metadata_only) {
                    WriteStdout(L"\n");
                    return true;
                }

                const everytwins::SampleHashResult sample = sample_hasher.Hash(candidate);
                if (!sample.Succeeded()) {
                    ++sample_failure_count;
                    ++group_sample_failure_count;
                    WriteStdout(everytwins::FormatText(
                        everytwins::TextId::CliSampleStatusTemplate,
                        {SampleStatusName(sample.status)}));
                    if (!sample.message.empty()) {
                        WriteStdout(L"    " + sample.message + L"\n");
                    }
                    return true;
                }

                ++sample_success_count;
                sample_bytes_read += sample.bytes_read;
                if (sample.coverage == everytwins::HashCoverage::Full) {
                    ++sample_full_coverage_count;
                    WriteStdout(everytwins::FormatText(
                        everytwins::TextId::CliFullCoverageTemplate,
                        {std::to_wstring(sample.bytes_read)}));
                } else {
                    WriteStdout(everytwins::FormatText(
                        everytwins::TextId::CliSampledCoverageTemplate,
                        {std::to_wstring(sample.bytes_read)}));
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
                grouping_error.message = everytwins::Text(everytwins::TextId::CliSizeGroupOutputStopped);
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
                        WriteStdout(everytwins::FormatText(
                            everytwins::TextId::CliContentMatchedTemplate,
                            {fingerprint, std::to_wstring(candidates.size())}));
                    } else {
                        WriteStdout(everytwins::FormatText(
                            everytwins::TextId::CliSampleMatchedTemplate,
                            {fingerprint, std::to_wstring(candidates.size())}));
                    }
                    continue;
                }

                WriteStdout(everytwins::FormatText(
                    everytwins::TextId::CliSampleMatchedFollowupTemplate,
                    {fingerprint, std::to_wstring(candidates.size())}));
                std::map<std::wstring, std::uint64_t> full_hash_buckets;
                std::uint64_t group_full_hash_failure_count{};
                for (const SampleCandidate& candidate : candidates) {
                    WriteStdout(L"    " + EscapePathForOutput(candidate.metadata.path));
                    everytwins::FullHashValue full_fingerprint{};
                    if (candidate.coverage == everytwins::HashCoverage::Full) {
                        full_fingerprint.bytes = candidate.fingerprint.bytes;
                        ++full_hash_success_count;
                        ++full_hash_reused_count;
                        WriteStdout(everytwins::Text(everytwins::TextId::CliFullHashReused));
                    } else {
                        ++full_hash_attempt_count;
                        const everytwins::FullHashResult full_hash = full_hasher.Hash(candidate.metadata);
                        if (!full_hash.Succeeded()) {
                            ++full_hash_failure_count;
                            ++group_full_hash_failure_count;
                            WriteStdout(everytwins::FormatText(
                                everytwins::TextId::CliFullHashStatusTemplate,
                                {FullHashStatusName(full_hash.status)}));
                            if (!full_hash.message.empty()) {
                                WriteStdout(L"      " + full_hash.message + L"\n");
                            }
                            continue;
                        }

                        ++full_hash_success_count;
                        full_hash_bytes_read += full_hash.bytes_read;
                        full_fingerprint = full_hash.fingerprint;
                        WriteStdout(everytwins::FormatText(
                            everytwins::TextId::CliFullHashedTemplate,
                            {std::to_wstring(full_hash.bytes_read)}));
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
                        WriteStdout(everytwins::FormatText(
                            everytwins::TextId::CliDuplicateConfirmedTemplate,
                            {full_hash, std::to_wstring(count)}));
                    } else {
                        group_full_hash_rejected_count += count;
                    }
                }
                full_hash_rejected_count += group_full_hash_rejected_count;
                full_hash_matched_count += group_full_hash_matched_count;
                full_hash_matched_group_count += group_full_hash_matched_group_count;
                WriteStdout(everytwins::FormatText(
                    everytwins::TextId::CliFullHashSummaryTemplate,
                    {std::to_wstring(group_full_hash_rejected_count),
                     std::to_wstring(group_full_hash_failure_count),
                     std::to_wstring(group_full_hash_matched_count),
                     std::to_wstring(group_full_hash_matched_group_count)}));
            }
            sample_rejected_count += group_sample_rejected_count;
            sample_matched_count += group_sample_matched_count;
            sample_matched_group_count += group_sample_matched_group_count;
            WriteStdout(everytwins::FormatText(
                everytwins::TextId::CliSampleSummaryTemplate,
                {std::to_wstring(group_sample_rejected_count),
                 std::to_wstring(group_sample_failure_count),
                 std::to_wstring(group_sample_matched_count),
                 std::to_wstring(group_sample_matched_group_count)}));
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

    WriteStdout(everytwins::FormatText(
        everytwins::TextId::CliQuerySummaryTemplate,
        {statistics.search_expression,
         std::to_wstring(statistics.native_result_count),
         std::to_wstring(statistics.file_result_count),
         std::to_wstring(statistics.emitted_candidate_count),
         std::to_wstring(statistics.skipped_outside_scope_count),
         std::to_wstring(statistics.skipped_root_result_count),
         std::to_wstring(statistics.skipped_reparse_point_count),
         std::to_wstring(statistics.skipped_unsupported_volume_count),
         std::to_wstring(statistics.skipped_invalid_result_count)}));

    WriteStdout(everytwins::FormatText(
        everytwins::TextId::CliGroupingSummaryTemplate,
        {std::to_wstring(grouping_statistics.source_size_group_count),
         std::to_wstring(emitted_group_count),
         std::to_wstring(grouping_statistics.discarded_singleton_count),
         std::to_wstring(grouping_statistics.largest_group_entry_count),
         std::to_wstring(grouping_statistics.max_in_memory_group_entry_count),
         std::to_wstring(grouping_statistics.spilled_group_count),
         std::to_wstring(grouping_statistics.spilled_entry_count)}));

    if (!command_line.metadata_only) {
        WriteStdout(everytwins::FormatText(
            everytwins::TextId::CliSampleOverallSummaryTemplate,
            {std::to_wstring(sample_success_count),
             std::to_wstring(sample_bytes_read),
             std::to_wstring(sample_full_coverage_count),
             std::to_wstring(sample_failure_count),
             std::to_wstring(sample_rejected_count),
             std::to_wstring(sample_matched_count),
             std::to_wstring(sample_matched_group_count)}));
        if (command_line.hash_mode == HashMode::SampleOnly) {
            WriteStdout(everytwins::Text(everytwins::TextId::CliSampleOnlyModeTemplate));
        } else {
            WriteStdout(everytwins::FormatText(
                everytwins::TextId::CliFullHashOverallSummaryTemplate,
                {std::to_wstring(full_hash_attempt_count),
                 std::to_wstring(full_hash_success_count),
                 std::to_wstring(full_hash_reused_count),
                 std::to_wstring(full_hash_bytes_read),
                 std::to_wstring(full_hash_failure_count),
                 std::to_wstring(full_hash_rejected_count),
                 std::to_wstring(full_hash_matched_count),
                 std::to_wstring(full_hash_matched_group_count)}));
        }
    }

    if (statistics.callback_stopped) {
        WriteStdout(everytwins::Text(everytwins::TextId::CliLimitStopped));
    }

    return 0;
}
