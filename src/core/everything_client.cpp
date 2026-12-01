#include "everytwins/everything_client.h"
#include "everytwins/candidate_scope.h"
#include "everytwins/localization.h"
#include "win32_internal.h"

// The official SDK3 source is compiled into this executable. Defining the
// import macro empty here gives this translation unit ordinary declarations
// instead of declarations imported from a separate SDK DLL.
#define EVERYTHING3_USERAPI
#include <Everything3.h>

#include <algorithm>
#include <limits>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace everytwins {
namespace {

constexpr std::size_t kViewportEntryCount = 4096U;
constexpr std::size_t kMaximumPathCharacters = 32768U;

std::mutex& EverythingSdkMutex() {
    static std::mutex mutex;
    return mutex;
}

std::wstring BuildPipePath(const wchar_t* instance_name) {
    std::wstring path = L"\\\\.\\pipe\\Everything IPC";
    if (instance_name != nullptr && *instance_name != L'\0') {
        path += L" (";
        path += instance_name;
        path += L")";
    }
    return path;
}

DWORD ProbeNamedPipeAccess(const wchar_t* instance_name) {
    const std::wstring path = BuildPipePath(instance_name);
    const HANDLE pipe = CreateFileW(
        path.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (pipe == INVALID_HANDLE_VALUE) {
        return GetLastError();
    }
    CloseHandle(pipe);
    return ERROR_SUCCESS;
}

std::wstring DescribeSdkError(const DWORD error) {
    switch (error) {
    case EVERYTHING3_OK:
        return Text(TextId::CoreSdkNoError);
    case EVERYTHING3_ERROR_OUT_OF_MEMORY:
        return Text(TextId::CoreSdkOutOfMemory);
    case EVERYTHING3_ERROR_IPC_PIPE_NOT_FOUND:
        return Text(TextId::CoreSdkNotFound);
    case EVERYTHING3_ERROR_DISCONNECTED:
        return Text(TextId::CoreSdkDisconnected);
    case EVERYTHING3_ERROR_INVALID_PARAMETER:
        return Text(TextId::CoreSdkInvalidParameter);
    case EVERYTHING3_ERROR_BAD_REQUEST:
        return Text(TextId::CoreSdkRejected);
    case EVERYTHING3_ERROR_CANCELLED:
        return Text(TextId::CoreSdkCancelled);
    case EVERYTHING3_ERROR_SERVER:
        return Text(TextId::CoreSdkInternalError);
    case EVERYTHING3_ERROR_BAD_RESPONSE:
        return Text(TextId::CoreSdkInvalidResponse);
    default:
        return FormatText(TextId::CoreSdkErrorTemplate, {std::to_wstring(error)});
    }
}

void SetError(
    EverythingError& error,
    const EverythingErrorCode code,
    const DWORD sdk_error,
    std::wstring message) {
    error.code = code;
    error.sdk_error = sdk_error;
    error.message = std::move(message);
}

std::wstring ToSearchDirectoryPath(const std::filesystem::path& input) {
    std::wstring value = input.lexically_normal().native();
    std::replace(value.begin(), value.end(), L'/', L'\\');

    while (value.size() > 3U && value.back() == L'\\') {
        value.pop_back();
    }

    if (value.empty()) {
        return value;
    }

    if (value.size() == 2U && value[1] == L':') {
        value.push_back(L'\\');
    } else if (value.back() != L'\\') {
        value.push_back(L'\\');
    }

    return value;
}

std::wstring QuoteSearchPath(const std::filesystem::path& input) {
    return L"\"" + ToSearchDirectoryPath(input) + L"\"";
}

class ScopeMatcher final {
public:
    explicit ScopeMatcher(const QueryOptions& options)
        : candidate_scope_(options) {
    }

    [[nodiscard]] bool IsInScope(const std::filesystem::path& candidate_path) const {
        return candidate_scope_.IsInScope(candidate_path);
    }

    [[nodiscard]] bool IsSupportedLocalVolume(const std::filesystem::path& candidate_path) {
        std::wstring candidate = candidate_path.lexically_normal().native();
        std::replace(candidate.begin(), candidate.end(), L'/', L'\\');
        if (candidate.size() < 3U || candidate[1] != L':' || candidate[2] != L'\\') {
            return false;
        }

        const std::wstring volume_root = candidate.substr(0, 3U);
        const std::wstring volume_key = detail::LowercaseInvariant(volume_root);
        const auto known = supported_volumes_.find(volume_key);
        if (known != supported_volumes_.end()) {
            return known->second;
        }

        bool is_supported = false;
        if (GetDriveTypeW(volume_root.c_str()) == DRIVE_FIXED) {
            wchar_t file_system_name[MAX_PATH]{};
            if (GetVolumeInformationW(
                    volume_root.c_str(),
                    nullptr,
                    0,
                    nullptr,
                    nullptr,
                    nullptr,
                    file_system_name,
                    static_cast<DWORD>(std::size(file_system_name)))) {
                const std::wstring_view file_system(file_system_name);
                is_supported = detail::EqualsOrdinalIgnoreCase(file_system, L"NTFS") ||
                               detail::EqualsOrdinalIgnoreCase(file_system, L"ReFS");
            }
        }

        supported_volumes_.emplace(volume_key, is_supported);
        return is_supported;
    }

private:
    CandidateScope candidate_scope_;
    std::unordered_map<std::wstring, bool> supported_volumes_{};
};

bool ReadResultText(
    const EVERYTHING3_RESULT_LIST* result_list,
    const std::size_t index,
    const DWORD property_id,
    std::wstring& scratch,
    std::size_t& out_length) {
    if (scratch.size() < kMaximumPathCharacters) {
        scratch.resize(kMaximumPathCharacters);
    }
    const std::size_t copied = Everything3_GetResultPropertyTextW(
        result_list,
        index,
        property_id,
        scratch.data(),
        scratch.size());
    if (copied == 0U) {
        out_length = 0U;
        return false;
    }

    const std::size_t bound = (std::min)(copied, scratch.size());
    const wchar_t* begin = scratch.data();
    const wchar_t* end = begin + bound;
    const wchar_t* nul = std::find(begin, end, L'\0');
    out_length = static_cast<std::size_t>(nul - begin);
    return out_length > 0U;
}

std::optional<std::filesystem::path> ReadResultPath(
    const EVERYTHING3_RESULT_LIST* result_list,
    const std::size_t index,
    std::wstring& path_scratch,
    std::wstring& name_scratch) {
    std::size_t path_len = 0U;
    std::size_t name_len = 0U;
    if (!ReadResultText(result_list, index, EVERYTHING3_PROPERTY_ID_PATH, path_scratch, path_len) ||
        !ReadResultText(result_list, index, EVERYTHING3_PROPERTY_ID_NAME, name_scratch, name_len)) {
        return std::nullopt;
    }

    std::filesystem::path full_path(std::wstring_view(path_scratch.data(), path_len));
    full_path /= std::wstring_view(name_scratch.data(), name_len);
    return full_path;
}

FILETIME FileTimeFromUint64(const std::uint64_t value) {
    ULARGE_INTEGER converted{};
    converted.QuadPart = value;
    return FILETIME{converted.LowPart, converted.HighPart};
}

bool ConfigureSearch(
    EVERYTHING3_SEARCH_STATE* search_state,
    const std::wstring& expression,
    const ScanOrder order,
    std::wstring& failed_step) {
    const EVERYTHING3_BOOL ascending = order == ScanOrder::SizeAscending ? TRUE : FALSE;
    const auto require = [&failed_step](const EVERYTHING3_BOOL succeeded, const wchar_t* step) {
        if (succeeded != FALSE) {
            return true;
        }
        failed_step = step;
        return false;
    };

    if (!(require(Everything3_SetSearchTextW(search_state, expression.c_str()), Text(TextId::CoreEverythingSearchText)) &&
          require(Everything3_SetSearchSort(search_state, EVERYTHING3_PROPERTY_ID_SIZE, ascending), Text(TextId::CoreEverythingSizeSort)) &&
          require(Everything3_AddSearchPropertyRequest(search_state, EVERYTHING3_PROPERTY_ID_PATH), Text(TextId::CoreEverythingPathProperty)) &&
          require(Everything3_AddSearchPropertyRequest(search_state, EVERYTHING3_PROPERTY_ID_NAME), Text(TextId::CoreEverythingNameProperty)) &&
          require(Everything3_AddSearchPropertyRequest(search_state, EVERYTHING3_PROPERTY_ID_SIZE), Text(TextId::CoreEverythingSizeProperty)) &&
          require(Everything3_AddSearchPropertyRequest(search_state, EVERYTHING3_PROPERTY_ID_DATE_MODIFIED), Text(TextId::CoreEverythingModifiedProperty)) &&
          require(Everything3_AddSearchPropertyRequest(search_state, EVERYTHING3_PROPERTY_ID_ATTRIBUTES), Text(TextId::CoreEverythingAttributesProperty)))) {
        return false;
    }

    // SDK 3.0.0.9 updates both viewport fields but its two setter functions
    // return FALSE even for a valid state. Do not use their return values for
    // success detection; the official SDK example likewise treats them as
    // mutators only.
    Everything3_SetSearchViewportOffset(search_state, 0U);
    Everything3_SetSearchViewportCount(search_state, kViewportEntryCount);
    return true;
}

bool HasExpectedSizeSort(
    const EVERYTHING3_RESULT_LIST* result_list,
    const ScanOrder expected_order) {
    if (result_list == nullptr || Everything3_GetResultListSortCount(result_list) == 0U) {
        return false;
    }

    const bool expected_ascending = expected_order == ScanOrder::SizeAscending;
    return Everything3_GetResultListSortPropertyId(result_list, 0U) == EVERYTHING3_PROPERTY_ID_SIZE &&
           (Everything3_GetResultListSortAscending(result_list, 0U) != FALSE) == expected_ascending;
}

std::wstring DescribeResultListSort(const EVERYTHING3_RESULT_LIST* result_list) {
    if (result_list == nullptr) {
        return Text(TextId::CoreEverythingNoResultList);
    }

    const std::size_t sort_count = Everything3_GetResultListSortCount(result_list);
    if (sort_count == 0U) {
        return Text(TextId::CoreEverythingNoSort);
    }

    const DWORD property_id = Everything3_GetResultListSortPropertyId(result_list, 0U);
    const bool ascending = Everything3_GetResultListSortAscending(result_list, 0U) != FALSE;
    return FormatText(
        TextId::CoreEverythingPropertySortTemplate,
        {std::to_wstring(property_id), Text(ascending ? TextId::CoreEverythingAscending : TextId::CoreEverythingDescending)});
}

} // namespace

bool EverythingVersion::MeetsMinimumRequirement() const noexcept {
    return major > 1U || (major == 1U && minor >= 5U);
}

std::wstring EverythingVersion::ToString() const {
    return std::to_wstring(major) + L"." + std::to_wstring(minor) + L"." +
           std::to_wstring(revision) + L"." + std::to_wstring(build);
}

EverythingClient::~EverythingClient() {
    std::scoped_lock lock(EverythingSdkMutex());
    if (client_ != nullptr) {
        Everything3_DestroyClient(static_cast<EVERYTHING3_CLIENT*>(client_));
        client_ = nullptr;
    }
}

bool EverythingClient::Connect(
    EverythingCapabilities& capabilities,
    EverythingError& error,
    const EverythingConnectionOptions& options) {
    std::scoped_lock lock(EverythingSdkMutex());

    if (client_ != nullptr) {
        Everything3_DestroyClient(static_cast<EVERYTHING3_CLIENT*>(client_));
        client_ = nullptr;
        capabilities_.reset();
    }

    const bool using_default_instance_names = options.instance_names.empty();
    const std::vector<std::wstring> default_instance_names = {L"", L"1.5a"};
    const std::vector<std::wstring>& instance_names =
        options.instance_names.empty() ? default_instance_names : options.instance_names;

    DWORD last_error = EVERYTHING3_ERROR_IPC_PIPE_NOT_FOUND;
    std::size_t connected_instance_index = instance_names.size();
    EVERYTHING3_CLIENT* connected_client = nullptr;
    for (std::size_t index = 0; index < instance_names.size(); ++index) {
        const wchar_t* instance_name = instance_names[index].empty() ? nullptr : instance_names[index].c_str();
        connected_client = Everything3_ConnectW(instance_name);
        if (connected_client != nullptr) {
            connected_instance_index = index;
            break;
        }
        last_error = Everything3_GetLastError();
    }

    if (connected_client == nullptr) {
        const std::wstring* denied_attempt = nullptr;
        for (std::size_t index = 0; index < instance_names.size(); ++index) {
            const wchar_t* instance_name = instance_names[index].empty() ? nullptr : instance_names[index].c_str();
            if (ProbeNamedPipeAccess(instance_name) == ERROR_ACCESS_DENIED) {
                denied_attempt = &instance_names[index];
                break;
            }
        }
        if (denied_attempt != nullptr) {
            SetError(
                error,
                EverythingErrorCode::IpcUnavailable,
                ERROR_ACCESS_DENIED,
                FormatText(
                    TextId::CoreEverythingAccessDeniedTemplate,
                    {denied_attempt->empty() ? Text(TextId::CoreEverythingDefaultInstance) : *denied_attempt,
                     Text(TextId::CoreEverythingSameUserHint)}));
            return false;
        }
        SetError(
            error,
            EverythingErrorCode::IpcUnavailable,
            last_error,
            DescribeSdkError(last_error) + L" " +
                (using_default_instance_names
                     ? Text(TextId::CoreEverythingAttemptedDefaultInstances)
                     : Text(TextId::CoreEverythingAttemptedConfiguredInstances)) + L" " +
                Text(TextId::CoreEverythingSameUserHint));
        return false;
    }

    EverythingCapabilities detected{};
    const auto read_version_field = [&](auto getter, std::uint32_t& out_value, DWORD& out_error) -> bool {
        ::SetLastError(EVERYTHING3_OK);
        out_value = getter(connected_client);
        if (out_value == 0U) {
            const DWORD err = Everything3_GetLastError();
            if (err != EVERYTHING3_OK) {
                out_error = err;
                return false;
            }
        }
        return true;
    };

    DWORD version_error = EVERYTHING3_OK;
    if (!read_version_field(Everything3_GetMajorVersion, detected.version.major, version_error) ||
        !read_version_field(Everything3_GetMinorVersion, detected.version.minor, version_error) ||
        !read_version_field(Everything3_GetRevision, detected.version.revision, version_error) ||
        !read_version_field(Everything3_GetBuildNumber, detected.version.build, version_error) ||
        !read_version_field(Everything3_GetIPCPipeVersion, detected.ipc_pipe_version, version_error)) {
        Everything3_DestroyClient(connected_client);
        SetError(error, EverythingErrorCode::IpcUnavailable, version_error, DescribeSdkError(version_error));
        return false;
    }

    if (!detected.version.MeetsMinimumRequirement()) {
        Everything3_DestroyClient(connected_client);
        SetError(
            error,
            EverythingErrorCode::VersionTooOld,
            EVERYTHING3_OK,
            FormatText(TextId::CoreEverythingVersionRequiredTemplate, {detected.version.ToString()}));
        return false;
    }

    detected.instance_name = instance_names[connected_instance_index];
    detected.supports_modern_dupe = true;
    ::SetLastError(EVERYTHING3_OK);
    const EVERYTHING3_BOOL fast_sort =
        Everything3_IsPropertyFastSort(connected_client, EVERYTHING3_PROPERTY_ID_SIZE);
    detected.supports_fast_size_sort = fast_sort != FALSE;
    if (fast_sort == FALSE) {
        const DWORD sort_error = Everything3_GetLastError();
        if (sort_error != EVERYTHING3_OK) {
            Everything3_DestroyClient(connected_client);
            SetError(error, EverythingErrorCode::IpcUnavailable, sort_error, DescribeSdkError(sort_error));
            return false;
        }
    }
    detected.supports_paged_results = true;

    client_ = connected_client;
    capabilities_ = detected;
    capabilities = detected;
    error = {};
    return true;
}

std::wstring EverythingClient::BuildSearchExpression(const QueryOptions& options) {
    std::vector<std::wstring> terms;
    terms.reserve(options.include_paths.size() + options.exclude_paths.size() + 3U);

    if (!options.include_paths.empty()) {
        std::wstring included = L"<";
        for (std::size_t index = 0; index < options.include_paths.size(); ++index) {
            if (index != 0U) {
                included += L" | ";
            }
            included += QuoteSearchPath(options.include_paths[index]);
        }
        included += L">";
        terms.push_back(std::move(included));
    }

    terms.push_back(L"file:");
    if (options.minimum_size_bytes > 0U) {
        terms.push_back(L"size:>=" + std::to_wstring(options.minimum_size_bytes));
    }
    for (const auto& path : options.exclude_paths) {
        terms.push_back(L"!" + QuoteSearchPath(path));
    }
    // Everything's dupe:size search function has its own default descending
    // sort. Its explicit direction suffix is required because the search
    // function can override Everything3_SetSearchSort.
    terms.push_back(options.scan_order == ScanOrder::SizeAscending
        ? L"dupe:size-ascending"
        : L"dupe:size-descending");

    std::wstring expression;
    for (std::size_t index = 0; index < terms.size(); ++index) {
        if (index != 0U) {
            expression.push_back(L' ');
        }
        expression += terms[index];
    }
    return expression;
}

bool EverythingClient::EnumerateSizeDuplicateCandidates(
    const QueryOptions& options,
    const CandidateCallback& on_candidate,
    QueryStatistics& statistics,
    EverythingError& error) {
    if (!on_candidate) {
        SetError(error, EverythingErrorCode::InvalidOptions, EVERYTHING3_OK, Text(TextId::CoreEverythingCallbackRequired));
        return false;
    }
    if (!capabilities_.has_value()) {
        EverythingCapabilities ignored{};
        if (!Connect(ignored, error)) {
            return false;
        }
    }

    statistics = {};
    statistics.search_expression = BuildSearchExpression(options);
    ScopeMatcher scope_matcher(options);

    std::unique_lock lock(EverythingSdkMutex());
    auto* client = static_cast<EVERYTHING3_CLIENT*>(client_);
    if (client == nullptr) {
        SetError(error, EverythingErrorCode::IpcUnavailable, EVERYTHING3_ERROR_DISCONNECTED, Text(TextId::CoreEverythingDisconnected));
        return false;
    }

    EVERYTHING3_SEARCH_STATE* search_state = Everything3_CreateSearchState();
    std::wstring configure_failed_step;
    if (search_state == nullptr || !ConfigureSearch(search_state, statistics.search_expression, options.scan_order, configure_failed_step)) {
        const DWORD sdk_error = Everything3_GetLastError();
        if (search_state != nullptr) {
            Everything3_DestroySearchState(search_state);
        }
        SetError(
            error,
            EverythingErrorCode::QueryFailed,
            sdk_error,
            FormatText(TextId::CoreEverythingConfigureFailedTemplate, {configure_failed_step, DescribeSdkError(sdk_error)}));
        return false;
    }

    std::wstring path_scratch(kMaximumPathCharacters, L'\0');
    std::wstring name_scratch(kMaximumPathCharacters, L'\0');
    std::vector<FileMetadata> viewport_candidates;

    bool first_viewport = true;
    std::size_t expected_result_count{};
    std::size_t next_offset{};
    for (;;) {
        EVERYTHING3_RESULT_LIST* result_list = first_viewport
            ? Everything3_Search(client, search_state)
            : Everything3_GetResults(client, search_state);
        if (result_list == nullptr) {
            const DWORD sdk_error = Everything3_GetLastError();
            Everything3_DestroySearchState(search_state);
            SetError(
                error,
                EverythingErrorCode::QueryFailed,
                sdk_error,
                FormatText(TextId::CoreEverythingExecuteFailedTemplate, {DescribeSdkError(sdk_error)}));
            return false;
        }

        const std::size_t result_count = Everything3_GetResultListCount(result_list);
        const std::size_t viewport_offset = Everything3_GetResultListViewportOffset(result_list);
        const std::size_t viewport_count = Everything3_GetResultListViewportCount(result_list);
        // An empty query result has no ordering to validate. Non-empty result
        // lists must report the exact size property and direction requested.
        if (result_count != 0U && !HasExpectedSizeSort(result_list, options.scan_order)) {
            const std::wstring actual_sort = DescribeResultListSort(result_list);
            Everything3_DestroyResultList(result_list);
            Everything3_DestroySearchState(search_state);
            const std::wstring message = FormatText(
                TextId::CoreEverythingUnexpectedSortTemplate,
                {options.scan_order == ScanOrder::SizeAscending
                     ? Text(TextId::CoreEverythingAscending)
                     : Text(TextId::CoreEverythingDescending),
                 actual_sort});
            SetError(
                error,
                EverythingErrorCode::QueryFailed,
                EVERYTHING3_OK,
                std::move(message));
            return false;
        }
        if (first_viewport) {
            expected_result_count = result_count;
            statistics.native_result_count = result_count;
        } else if (result_count != expected_result_count || viewport_offset != next_offset) {
            Everything3_DestroyResultList(result_list);
            Everything3_DestroySearchState(search_state);
            SetError(error, EverythingErrorCode::QuerySnapshotChanged, EVERYTHING3_OK, Text(TextId::CoreEverythingSnapshotChanged));
            return false;
        }

        if (viewport_count == 0U && next_offset < expected_result_count) {
            Everything3_DestroyResultList(result_list);
            Everything3_DestroySearchState(search_state);
            SetError(error, EverythingErrorCode::QueryFailed, EVERYTHING3_OK, Text(TextId::CoreEverythingEmptyViewport));
            return false;
        }

        viewport_candidates.clear();
        viewport_candidates.reserve(viewport_count);
        for (std::size_t index = 0; index < viewport_count; ++index) {
            if (Everything3_IsFolderResult(result_list, index) != FALSE) {
                continue;
            }
            if (Everything3_IsRootResult(result_list, index) != FALSE) {
                ++statistics.skipped_root_result_count;
                continue;
            }

            ++statistics.file_result_count;
            const auto path = ReadResultPath(result_list, index, path_scratch, name_scratch);
            const std::uint64_t size = Everything3_GetResultSize(result_list, index);
            const std::uint64_t modified = Everything3_GetResultDateModified(result_list, index);
            const DWORD attributes = Everything3_GetResultAttributes(result_list, index);
            if (!path.has_value() || size == std::numeric_limits<std::uint64_t>::max() ||
                modified == std::numeric_limits<std::uint64_t>::max() ||
                attributes == std::numeric_limits<DWORD>::max()) {
                ++statistics.skipped_invalid_result_count;
                continue;
            }
            if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0U) {
                ++statistics.skipped_reparse_point_count;
                continue;
            }
            if (!scope_matcher.IsInScope(*path)) {
                ++statistics.skipped_outside_scope_count;
                continue;
            }
            if (!scope_matcher.IsSupportedLocalVolume(*path)) {
                ++statistics.skipped_unsupported_volume_count;
                continue;
            }

            FileMetadata metadata{};
            metadata.path = *path;
            metadata.size = size;
            metadata.modified_time = FileTimeFromUint64(modified);
            metadata.attributes = attributes;
            metadata.query_sequence = next_offset + index;
            viewport_candidates.push_back(std::move(metadata));
        }

        Everything3_DestroyResultList(result_list);

        // Release the global SDK mutex before invoking user callbacks so
        // downstream hashing, byte comparison, or pause waits never block or
        // deadlock other EverythingClient operations.
        lock.unlock();
        for (const FileMetadata& metadata : viewport_candidates) {
            ++statistics.emitted_candidate_count;
            if (!on_candidate(metadata)) {
                statistics.callback_stopped = true;
                lock.lock();
                Everything3_DestroySearchState(search_state);
                error = {};
                return true;
            }
        }
        lock.lock();

        if (next_offset + viewport_count >= expected_result_count) {
            break;
        }

        ::SetLastError(EVERYTHING3_OK);
        if (Everything3_IsResultListChange(client) != FALSE) {
            Everything3_DestroySearchState(search_state);
            SetError(error, EverythingErrorCode::QuerySnapshotChanged, EVERYTHING3_OK, Text(TextId::CoreEverythingSnapshotChanged));
            return false;
        }
        const DWORD change_error = Everything3_GetLastError();
        if (change_error != EVERYTHING3_OK) {
            Everything3_DestroySearchState(search_state);
            SetError(error, EverythingErrorCode::QueryFailed, change_error, DescribeSdkError(change_error));
            return false;
        }

        next_offset += viewport_count;
        Everything3_SetSearchViewportOffset(search_state, next_offset);
        first_viewport = false;
    }

    Everything3_DestroySearchState(search_state);
    error = {};
    return true;
}

} // namespace everytwins
