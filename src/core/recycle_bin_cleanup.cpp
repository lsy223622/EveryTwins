#include "everytwins/recycle_bin_cleanup.h"

#include "everytwins/byte_comparator.h"
#include "everytwins/localization.h"
#include "file_identity_internal.h"
#include "win32_internal.h"

#include <ShlObj.h>
#include <Shellapi.h>
#include <shobjidl.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <memory>
#include <sstream>
#include <string_view>
#include <system_error>
#include <utility>

namespace everytwins {
namespace {

template <typename Interface>
class ComPtr final {
public:
    ~ComPtr() {
        if (value_ != nullptr) {
            value_->Release();
        }
    }

    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;

    ComPtr() = default;

    [[nodiscard]] Interface* get() const noexcept {
        return value_;
    }

    [[nodiscard]] Interface** put() noexcept {
        return &value_;
    }

private:
    Interface* value_{};
};

[[nodiscard]] RecycleBinCleanupStatus StatusFromWin32Error(const DWORD error_code) noexcept {
    switch (error_code) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_DEVICE_NOT_CONNECTED:
    case ERROR_BAD_NETPATH:
    case ERROR_NETWORK_UNREACHABLE:
        return RecycleBinCleanupStatus::Unavailable;
    case ERROR_ACCESS_DENIED:
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
        return RecycleBinCleanupStatus::AccessDenied;
    case ERROR_NOT_SUPPORTED:
        return RecycleBinCleanupStatus::UnsupportedFile;
    case ERROR_OPERATION_ABORTED:
    case ERROR_CANCELLED:
        return RecycleBinCleanupStatus::Cancelled;
    default:
        return RecycleBinCleanupStatus::IoError;
    }
}

[[nodiscard]] std::wstring DescribeWin32Error(const wchar_t* operation, const DWORD error_code) {
    return FormatText(
        TextId::CoreCleanupOperationFailedTemplate,
        {operation, std::to_wstring(error_code)});
}

void SetFailure(
    RecycleBinCleanupResult& result,
    const RecycleBinCleanupStatus status,
    const DWORD error_code,
    std::wstring message) {
    result.status = status;
    result.error_code = error_code;
    result.message = std::move(message);
}

[[nodiscard]] std::wstring NormalizePathForComparison(const std::filesystem::path& path) {
    std::wstring normalized = path.lexically_normal().native();
    for (wchar_t& ch : normalized) {
        if (ch == L'/') {
            ch = L'\\';
        }
    }
    if (normalized.rfind(L"\\\\?\\", 0U) == 0U && normalized.rfind(L"\\\\?\\UNC\\", 0U) != 0U) {
        normalized.erase(0U, 4U);
    }
    while (normalized.size() > 3U && normalized.back() == L'\\') {
        normalized.pop_back();
    }
    return normalized;
}

[[nodiscard]] bool HasSamePath(const std::filesystem::path& left, const std::filesystem::path& right) {
    return detail::EqualsOrdinalIgnoreCase(
        NormalizePathForComparison(left),
        NormalizePathForComparison(right));
}

[[nodiscard]] bool IsRemoteOrUnsupportedRecycleVolume(const std::filesystem::path& path) {
    std::wstring native = path.native();
    if (native.rfind(L"\\\\?\\UNC\\", 0U) == 0U) {
        return true;
    }
    if (native.rfind(L"\\\\?\\", 0U) == 0U) {
        native.erase(0U, 4U);
    } else if (native.rfind(L"\\\\", 0U) == 0U) {
        return true;
    }

    const std::filesystem::path root = std::filesystem::path(native).root_path();
    if (root.empty()) {
        return true;
    }
    const UINT drive_type = ::GetDriveTypeW(root.c_str());
    return drive_type != DRIVE_FIXED && drive_type != DRIVE_REMOVABLE;
}

[[nodiscard]] bool ValidateItem(
    const RecycleBinCleanupItem& item,
    RecycleBinCleanupResult& result) {
    if (item.file.path.empty()) {
        SetFailure(
            result,
            RecycleBinCleanupStatus::InvalidRequest,
            ERROR_INVALID_PARAMETER,
            Text(TextId::CoreCleanupMissingTarget));
        return false;
    }
    if (item.user_confirmed_candidate) {
        if (!item.retained_file.has_value() || item.retained_file->path.empty() ||
            HasSamePath(item.file.path, item.retained_file->path)) {
            SetFailure(
                result,
                RecycleBinCleanupStatus::InvalidRequest,
                ERROR_INVALID_DATA,
                Text(TextId::CoreCleanupRetainedPathRequired));
            return false;
        }
        return true;
    }
    if (!item.expected_identity.has_value()) {
        SetFailure(
            result,
            RecycleBinCleanupStatus::InvalidRequest,
            ERROR_INVALID_PARAMETER,
            Text(TextId::CoreCleanupMissingIdentity));
        return false;
    }
    if (item.file.size != item.expected_identity->size ||
        !detail::IsSameFileTime(item.file.modified_time, item.expected_identity->modified_time)) {
        SetFailure(
            result,
            RecycleBinCleanupStatus::InvalidRequest,
            ERROR_INVALID_DATA,
            Text(TextId::CoreCleanupMetadataMismatch));
        return false;
    }

    if (item.verification == DuplicateVerification::SameSizeCandidate ||
        item.verification == DuplicateVerification::SampleHashCandidate) {
        SetFailure(
            result,
            RecycleBinCleanupStatus::NotContentConfirmed,
            ERROR_NOT_SUPPORTED,
            Text(TextId::CoreCleanupVerificationRequired));
        return false;
    }
    if (!item.retained_file.has_value() || !item.retained_identity.has_value() ||
        item.retained_file->path.empty() || HasSamePath(item.file.path, item.retained_file->path)) {
        SetFailure(
            result,
            RecycleBinCleanupStatus::InvalidRequest,
            ERROR_INVALID_DATA,
            Text(TextId::CoreCleanupDifferentRetainedPath));
        return false;
    }
    if (item.retained_file->size != item.retained_identity->size ||
        !detail::IsSameFileTime(item.retained_file->modified_time, item.retained_identity->modified_time)) {
        SetFailure(
            result,
            RecycleBinCleanupStatus::InvalidRequest,
            ERROR_INVALID_DATA,
            Text(TextId::CoreCleanupRetainedIdentityMismatch));
        return false;
    }
    if (item.verification == DuplicateVerification::FullBlake3) {
        if (!item.expected_full_hash.has_value()) {
            SetFailure(
                result,
                RecycleBinCleanupStatus::InvalidRequest,
                ERROR_INVALID_DATA,
                Text(TextId::CoreCleanupMissingDigest));
            return false;
        }
        return true;
    }
    if (item.verification == DuplicateVerification::ByteForByte) {
        return true;
    }
    SetFailure(
        result,
        RecycleBinCleanupStatus::InvalidRequest,
        ERROR_INVALID_PARAMETER,
        Text(TextId::CoreCleanupUnknownVerificationMode));
    return false;
}

[[nodiscard]] bool ReadCurrentIdentity(
    const FileMetadata& file,
    FileIdentity& actual_identity,
    RecycleBinCleanupResult& result) {
    const std::wstring open_path = detail::ToExtendedLengthPath(file.path);
    const detail::ScopedHandle handle(::CreateFileW(
        open_path.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr));
    if (!handle.Valid()) {
        const DWORD error_code = ::GetLastError();
        SetFailure(result, StatusFromWin32Error(error_code), error_code,
                   DescribeWin32Error(Text(TextId::CoreCleanupOpenUserCandidate), error_code));
        return false;
    }
    DWORD identity_error{};
    const FileIdentityReadStatus identity_status = ReadFileIdentity(handle.Get(), actual_identity, identity_error);
    if (identity_status == FileIdentityReadStatus::Unsupported) {
        SetFailure(result, RecycleBinCleanupStatus::UnsupportedFile, identity_error,
                   Text(TextId::CoreCleanupDirectoryUnsupported));
        return false;
    }
    if (identity_status == FileIdentityReadStatus::Failed) {
        SetFailure(result, StatusFromWin32Error(identity_error), identity_error,
                   DescribeWin32Error(Text(TextId::CoreCleanupReadUserCandidateIdentity), identity_error));
        return false;
    }
    return true;
}

[[nodiscard]] bool ReadExpectedIdentity(
    const FileMetadata& file,
    const FileIdentity& expected_identity,
    FileIdentity& actual_identity,
    RecycleBinCleanupResult& result) {
    const std::wstring open_path = detail::ToExtendedLengthPath(file.path);
    const detail::ScopedHandle handle(::CreateFileW(
        open_path.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr));
    if (!handle.Valid()) {
        const DWORD error_code = ::GetLastError();
        SetFailure(
            result,
            StatusFromWin32Error(error_code),
            error_code,
            DescribeWin32Error(Text(TextId::CoreCleanupOpenFile), error_code));
        return false;
    }

    DWORD identity_error{};
    const FileIdentityReadStatus identity_status = ReadFileIdentity(
        handle.Get(), actual_identity, identity_error);
    if (identity_status == FileIdentityReadStatus::Unsupported) {
        SetFailure(
            result,
            RecycleBinCleanupStatus::UnsupportedFile,
            identity_error,
            Text(TextId::CoreCleanupDirectoryUnsupported));
        return false;
    }
    if (identity_status == FileIdentityReadStatus::Failed) {
        SetFailure(
            result,
            StatusFromWin32Error(identity_error),
            identity_error,
            DescribeWin32Error(Text(TextId::CoreCleanupReadFileIdentity), identity_error));
        return false;
    }
    if (!actual_identity.IsSameFileVersion(expected_identity)) {
        SetFailure(
            result,
            RecycleBinCleanupStatus::ChangedSinceVerification,
            ERROR_FILE_INVALID,
            Text(TextId::CoreCleanupChangedAfterVerification));
        return false;
    }
    return true;
}

[[nodiscard]] RecycleBinCleanupStatus StatusFromFullHash(const FullHashResult& result) noexcept {
    switch (result.status) {
    case FullHashStatus::Unavailable:
        return RecycleBinCleanupStatus::Unavailable;
    case FullHashStatus::AccessDenied:
        return RecycleBinCleanupStatus::AccessDenied;
    case FullHashStatus::UnsupportedFile:
        return RecycleBinCleanupStatus::UnsupportedFile;
    case FullHashStatus::ChangedDuringScan:
        return RecycleBinCleanupStatus::ChangedSinceVerification;
    case FullHashStatus::Cancelled:
        return RecycleBinCleanupStatus::Cancelled;
    default:
        return RecycleBinCleanupStatus::IoError;
    }
}

[[nodiscard]] RecycleBinCleanupStatus StatusFromByteComparison(
    const ByteComparisonResult& result) noexcept {
    switch (result.status) {
    case ByteComparisonStatus::Unavailable:
        return RecycleBinCleanupStatus::Unavailable;
    case ByteComparisonStatus::AccessDenied:
        return RecycleBinCleanupStatus::AccessDenied;
    case ByteComparisonStatus::UnsupportedFile:
        return RecycleBinCleanupStatus::UnsupportedFile;
    case ByteComparisonStatus::ChangedDuringScan:
        return RecycleBinCleanupStatus::ChangedSinceVerification;
    case ByteComparisonStatus::Cancelled:
        return RecycleBinCleanupStatus::Cancelled;
    default:
        return RecycleBinCleanupStatus::IoError;
    }
}

[[nodiscard]] const char* StatusName(const RecycleBinCleanupStatus status) noexcept {
    switch (status) {
    case RecycleBinCleanupStatus::ReadyForRecycle:
        return "ready-for-recycle";
    case RecycleBinCleanupStatus::Recycled:
        return "recycled";
    case RecycleBinCleanupStatus::InvalidRequest:
        return "invalid-request";
    case RecycleBinCleanupStatus::NotContentConfirmed:
        return "not-content-confirmed";
    case RecycleBinCleanupStatus::Unavailable:
        return "unavailable";
    case RecycleBinCleanupStatus::AccessDenied:
        return "access-denied";
    case RecycleBinCleanupStatus::UnsupportedFile:
        return "unsupported-file";
    case RecycleBinCleanupStatus::ChangedSinceVerification:
        return "changed-since-verification";
    case RecycleBinCleanupStatus::ContentMismatch:
        return "content-mismatch";
    case RecycleBinCleanupStatus::Cancelled:
        return "cancelled";
    case RecycleBinCleanupStatus::RecycleBinUnavailable:
        return "recycle-bin-unavailable";
    case RecycleBinCleanupStatus::ShellFailure:
        return "shell-failure";
    case RecycleBinCleanupStatus::AuditFailure:
        return "audit-failure";
    case RecycleBinCleanupStatus::IoError:
        return "io-error";
    }
    return "unknown";
}

[[nodiscard]] const char* VerificationName(const DuplicateVerification verification) noexcept {
    switch (verification) {
    case DuplicateVerification::SameSizeCandidate:
        return "same-size-candidate";
    case DuplicateVerification::SampleHashCandidate:
        return "sample-hash-candidate";
    case DuplicateVerification::FullBlake3:
        return "full-blake3";
    case DuplicateVerification::ByteForByte:
        return "byte-for-byte";
    }
    return "unknown";
}

[[nodiscard]] std::string ToUtf8(const std::wstring_view text) {
    if (text.empty()) {
        return {};
    }
    DWORD flags = WC_ERR_INVALID_CHARS;
    int bytes = ::WideCharToMultiByte(
        CP_UTF8,
        flags,
        text.data(),
        static_cast<int>(text.size()),
        nullptr,
        0,
        nullptr,
        nullptr);
    if (bytes <= 0) {
        flags = 0U;
        bytes = ::WideCharToMultiByte(
            CP_UTF8,
            flags,
            text.data(),
            static_cast<int>(text.size()),
            nullptr,
            0,
            nullptr,
            nullptr);
        if (bytes <= 0) {
            return {};
        }
    }
    std::string converted(static_cast<std::size_t>(bytes), '\0');
    if (::WideCharToMultiByte(
            CP_UTF8,
            flags,
            text.data(),
            static_cast<int>(text.size()),
            converted.data(),
            bytes,
            nullptr,
            nullptr) != bytes) {
        return {};
    }
    return converted;
}

[[nodiscard]] std::string EscapeJson(const std::string_view text) {
    std::string escaped;
    escaped.reserve(text.size());
    for (const unsigned char character : text) {
        switch (character) {
        case '"':
            escaped += "\\\"";
            break;
        case '\\':
            escaped += "\\\\";
            break;
        case '\b':
            escaped += "\\b";
            break;
        case '\f':
            escaped += "\\f";
            break;
        case '\n':
            escaped += "\\n";
            break;
        case '\r':
            escaped += "\\r";
            break;
        case '\t':
            escaped += "\\t";
            break;
        default:
            if (character < 0x20U) {
                constexpr char hex_digits[] = "0123456789abcdef";
                escaped += "\\u00";
                escaped += hex_digits[(character >> 4U) & 0x0FU];
                escaped += hex_digits[character & 0x0FU];
            } else {
                escaped += static_cast<char>(character);
            }
            break;
        }
    }
    return escaped;
}

[[nodiscard]] std::string FormatUtcTimestamp(const std::chrono::system_clock::time_point timestamp) {
    const std::time_t raw_time = std::chrono::system_clock::to_time_t(timestamp);
    std::tm utc{};
    if (::gmtime_s(&utc, &raw_time) != 0) {
        return "";
    }
    char text[32]{};
    const int count = std::snprintf(
        text,
        sizeof(text),
        "%04d-%02d-%02dT%02d:%02d:%02dZ",
        utc.tm_year + 1900,
        utc.tm_mon + 1,
        utc.tm_mday,
        utc.tm_hour,
        utc.tm_min,
        utc.tm_sec);
    return count > 0 ? std::string(text, static_cast<std::size_t>(count)) : std::string{};
}

[[nodiscard]] std::string FormatIdentity(const FileIdentity& identity) {
    constexpr char hex_digits[] = "0123456789abcdef";
    std::string file_id;
    file_id.reserve(identity.file_id.size() * 2U);
    for (const std::uint8_t byte : identity.file_id) {
        file_id += hex_digits[(byte >> 4U) & 0x0FU];
        file_id += hex_digits[byte & 0x0FU];
    }
    return file_id;
}

[[nodiscard]] std::string FormatIdentityJson(const std::optional<FileIdentity>& identity) {
    if (!identity.has_value()) {
        return "null";
    }
    std::ostringstream value;
    value << "{\"size\":" << identity->size
          << ",\"volumeSerial\":" << identity->volume_serial
          << ",\"fileId\":\"" << FormatIdentity(*identity) << "\"}";
    return value.str();
}

[[nodiscard]] bool EnsureAuditLogReady(
    const std::filesystem::path& audit_log_path,
    std::wstring& error_message) {
    if (audit_log_path.empty()) {
        error_message = Text(TextId::CoreCleanupAuditPathEmpty);
        return false;
    }
    std::error_code error;
    const std::filesystem::path parent = audit_log_path.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, error);
        if (error) {
            error_message = Text(TextId::CoreCleanupAuditDirectoryCreateFailed);
            return false;
        }
    }
    std::ofstream output(audit_log_path, std::ios::binary | std::ios::app);
    if (!output) {
        error_message = Text(TextId::CoreCleanupAuditOpenFailed);
        return false;
    }
    return true;
}

[[nodiscard]] RecycleBinCleanupResult RecycleOneLocalFile(const std::filesystem::path& path) {
    RecycleBinCleanupResult result{};
    if (IsRemoteOrUnsupportedRecycleVolume(path)) {
        SetFailure(
            result,
            RecycleBinCleanupStatus::RecycleBinUnavailable,
            ERROR_NOT_SUPPORTED,
            Text(TextId::CoreCleanupVolumeUnsupported));
        return result;
    }

    const detail::ScopedComInitialization com;
    if (!com.Succeeded()) {
        result.shell_error = com.hr();
        SetFailure(
            result,
            RecycleBinCleanupStatus::ShellFailure,
            ERROR_NOT_READY,
            Text(TextId::CoreCleanupComInitializationFailed));
        return result;
    }

    ComPtr<IFileOperation> file_operation;
    HRESULT operation_result = ::CoCreateInstance(
        CLSID_FileOperation,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(file_operation.put()));
    if (FAILED(operation_result)) {
        result.shell_error = operation_result;
        SetFailure(
            result,
            RecycleBinCleanupStatus::ShellFailure,
            ERROR_NOT_READY,
            Text(TextId::CoreCleanupFileOperationCreateFailed));
        return result;
    }

    operation_result = file_operation.get()->SetOperationFlags(
        FOF_ALLOWUNDO |
        FOF_NOCONFIRMATION |
        FOF_NOERRORUI |
        FOFX_EARLYFAILURE |
        FOFX_RECYCLEONDELETE);
    if (FAILED(operation_result)) {
        result.shell_error = operation_result;
        SetFailure(
            result,
            RecycleBinCleanupStatus::ShellFailure,
            ERROR_NOT_SUPPORTED,
            Text(TextId::CoreCleanupRecycleFlagsRejected));
        return result;
    }

    const std::wstring parsing_path = detail::ToExtendedLengthPath(path);
    ComPtr<IShellItem> shell_item;
    operation_result = ::SHCreateItemFromParsingName(
        parsing_path.c_str(),
        nullptr,
        IID_PPV_ARGS(shell_item.put()));
    if (FAILED(operation_result)) {
        result.shell_error = operation_result;
        SetFailure(
            result,
            RecycleBinCleanupStatus::RecycleBinUnavailable,
            ERROR_NOT_FOUND,
            Text(TextId::CoreCleanupShellResolveFailed));
        return result;
    }

    operation_result = file_operation.get()->DeleteItem(shell_item.get(), nullptr);
    if (SUCCEEDED(operation_result)) {
        operation_result = file_operation.get()->PerformOperations();
    }
    BOOL aborted{};
    const HRESULT aborted_result = file_operation.get()->GetAnyOperationsAborted(&aborted);
    result.shell_operation_aborted = SUCCEEDED(aborted_result) && aborted != FALSE;
    if (FAILED(operation_result)) {
        result.shell_error = operation_result;
        SetFailure(
            result,
            RecycleBinCleanupStatus::ShellFailure,
            ERROR_GEN_FAILURE,
            Text(TextId::CoreCleanupShellIncomplete));
        return result;
    }
    if (FAILED(aborted_result) || result.shell_operation_aborted) {
        result.shell_error = FAILED(aborted_result) ? aborted_result : S_OK;
        SetFailure(
            result,
            RecycleBinCleanupStatus::Cancelled,
            ERROR_CANCELLED,
            Text(TextId::CoreCleanupShellAborted));
        return result;
    }

    result.status = RecycleBinCleanupStatus::Recycled;
    result.moved_to_recycle_bin = true;
    result.message = Text(TextId::CoreCleanupMovedToRecycleBin);
    return result;
}

} // namespace

std::optional<RecycleBinCleanupItem> MakeRecycleBinCleanupItem(
    const DuplicateGroup& group,
    const std::size_t target_index,
    const std::size_t retained_index) {
    if (target_index >= group.files.size() || retained_index >= group.files.size() ||
        target_index == retained_index || group.verified_identities.size() != group.files.size()) {
        return std::nullopt;
    }

    RecycleBinCleanupItem item{};
    item.file = group.files[target_index];
    item.verification = group.verification;
    item.expected_identity = group.verified_identities[target_index];
    switch (group.verification) {
    case DuplicateVerification::FullBlake3:
        item.expected_full_hash = group.full_hash;
        item.retained_file = group.files[retained_index];
        item.retained_identity = group.verified_identities[retained_index];
        return item;
    case DuplicateVerification::ByteForByte:
        item.retained_file = group.files[retained_index];
        item.retained_identity = group.verified_identities[retained_index];
        return item;
    case DuplicateVerification::SameSizeCandidate:
    case DuplicateVerification::SampleHashCandidate:
        return std::nullopt;
    }
    return std::nullopt;
}

std::optional<RecycleBinCleanupItem> MakeUserSelectedRecycleBinCleanupItem(
    const DuplicateGroup& group,
    const std::size_t target_index,
    const std::size_t retained_index) {
    if (target_index >= group.files.size() || retained_index >= group.files.size() ||
        target_index == retained_index) {
        return std::nullopt;
    }
    RecycleBinCleanupItem item{};
    item.file = group.files[target_index];
    item.verification = group.verification;
    item.retained_file = group.files[retained_index];
    item.user_confirmed_candidate = true;
    return item;
}

RecycleBinCleanupResult PreflightRecycleBinCleanup(
    const RecycleBinCleanupItem& item,
    const std::stop_token stop_token) {
    RecycleBinCleanupResult result{};
    if (!ValidateItem(item, result)) {
        return result;
    }
    if (stop_token.stop_requested()) {
        SetFailure(
            result,
            RecycleBinCleanupStatus::Cancelled,
            ERROR_CANCELLED,
            Text(TextId::CoreCleanupPreflightCancelled));
        return result;
    }

    if (item.user_confirmed_candidate) {
        if (!ReadCurrentIdentity(item.file, result.actual_identity, result) ||
            !ReadCurrentIdentity(*item.retained_file, result.retained_actual_identity, result)) {
            return result;
        }
        result.status = RecycleBinCleanupStatus::ReadyForRecycle;
        result.message = Text(TextId::CoreCleanupUserCandidatePreflight);
        return result;
    }

    if (!ReadExpectedIdentity(item.file, *item.expected_identity, result.actual_identity, result)) {
        return result;
    }
    if (!ReadExpectedIdentity(
            *item.retained_file,
            *item.retained_identity,
            result.retained_actual_identity,
            result)) {
        return result;
    }
    if (stop_token.stop_requested()) {
        SetFailure(
            result,
            RecycleBinCleanupStatus::Cancelled,
            ERROR_CANCELLED,
            Text(TextId::CoreCleanupPreflightCancelled));
        return result;
    }

    if (item.verification == DuplicateVerification::FullBlake3) {
        const FullFileHasher hasher;
        const FullHashResult full_hash = hasher.Hash(item.file, stop_token);
        if (!full_hash.Succeeded()) {
            SetFailure(
                result,
                StatusFromFullHash(full_hash),
                full_hash.error_code,
                full_hash.message.empty()
                    ? Text(TextId::CoreCleanupFullHashRecheckFailed)
                    : full_hash.message);
            return result;
        }
        result.actual_identity = full_hash.final_identity;
        if (!result.actual_identity.IsSameFileVersion(*item.expected_identity)) {
            SetFailure(
                result,
                RecycleBinCleanupStatus::ChangedSinceVerification,
                ERROR_FILE_INVALID,
                Text(TextId::CoreCleanupFullHashChanged));
            return result;
        }
        if (full_hash.fingerprint != *item.expected_full_hash) {
            SetFailure(
                result,
                RecycleBinCleanupStatus::ContentMismatch,
                ERROR_INVALID_DATA,
                Text(TextId::CoreCleanupFullHashMismatch));
            return result;
        }
    } else if (item.verification == DuplicateVerification::ByteForByte) {
        const ByteComparator comparator;
        const ByteComparisonResult comparison = comparator.Compare(
            item.file,
            *item.expected_identity,
            *item.retained_file,
            *item.retained_identity,
            stop_token);
        if (!comparison.Succeeded()) {
            SetFailure(
                result,
                StatusFromByteComparison(comparison),
                comparison.error_code,
                comparison.message.empty()
                    ? Text(TextId::CoreCleanupByteRecheckFailed)
                    : comparison.message);
            return result;
        }
        result.actual_identity = comparison.first_final_identity;
        result.retained_actual_identity = comparison.second_final_identity;
        if (!comparison.contents_equal) {
            SetFailure(
                result,
                RecycleBinCleanupStatus::ContentMismatch,
                ERROR_INVALID_DATA,
                Text(TextId::CoreCleanupByteMismatch));
            return result;
        }
    }

    result.status = RecycleBinCleanupStatus::ReadyForRecycle;
    result.message = Text(TextId::CoreCleanupPreflightCompleted);
    return result;
}

RecycleBinAuditPathResult GetDefaultRecycleBinAuditLogPath() {
    RecycleBinAuditPathResult result{};
    const detail::ScopedComInitialization com;
    if (!com.Succeeded()) {
        result.error = com.hr();
        result.message = Text(TextId::CoreCleanupLocalAppDataFailed);
        return result;
    }

    PWSTR local_app_data{};
    const HRESULT folder_result = ::SHGetKnownFolderPath(
        FOLDERID_LocalAppData,
        KF_FLAG_DEFAULT,
        nullptr,
        &local_app_data);
    if (FAILED(folder_result) || local_app_data == nullptr) {
        result.error = folder_result;
        result.message = Text(TextId::CoreCleanupLocalAppDataMissing);
        return result;
    }
    const std::filesystem::path directory = std::filesystem::path(local_app_data) / L"EveryTwins" / L"audit";
    ::CoTaskMemFree(local_app_data);

    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) {
        result.error = HRESULT_FROM_WIN32(error.value());
        result.message = Text(TextId::CoreCleanupAuditDirectoryPerUserFailed);
        return result;
    }
    result.succeeded = true;
    result.path = directory / L"recycle-bin.jsonl";
    return result;
}

bool AppendRecycleBinAuditRecord(
    const std::filesystem::path& audit_log_path,
    const RecycleBinAuditRecord& record,
    std::wstring& error_message) {
    if (!EnsureAuditLogReady(audit_log_path, error_message)) {
        return false;
    }

    const std::string session_id = EscapeJson(ToUtf8(record.context.session_id));
    const std::string path = EscapeJson(ToUtf8(record.item.file.path.native()));
    const std::string message = EscapeJson(ToUtf8(record.result.message));
    const std::string timestamp = FormatUtcTimestamp(record.recorded_at);
    const std::string verified_at = FormatUtcTimestamp(record.context.verified_at);
    std::ostringstream line;
    line << "{\"schema\":\"EveryTwins.RecycleAudit.v1\""
         << ",\"recordedAt\":\"" << EscapeJson(timestamp) << '\"'
         << ",\"sessionId\":\"" << session_id << '\"'
         << ",\"path\":\"" << path << '\"'
         << ",\"verification\":\"" << VerificationName(record.item.verification) << '\"'
         << ",\"userConfirmedCandidate\":" << (record.item.user_confirmed_candidate ? "true" : "false")
         << ",\"verifiedAt\":\"" << EscapeJson(verified_at) << '\"'
         << ",\"expectedIdentity\":" << FormatIdentityJson(record.item.expected_identity)
         << ",\"actualIdentity\":{\"size\":" << record.result.actual_identity.size
         << ",\"volumeSerial\":" << record.result.actual_identity.volume_serial
         << ",\"fileId\":\"" << FormatIdentity(record.result.actual_identity) << "\"}"
         << ",\"selectedEstimatedReclaimBeforeBytes\":"
         << record.context.selected_estimated_reclaim_before_bytes
         << ",\"selectedEstimatedReclaimAfterBytes\":"
         << record.context.selected_estimated_reclaim_after_bytes
         << ",\"outcome\":\"" << StatusName(record.result.status) << '\"'
         << ",\"movedToRecycleBin\":" << (record.result.moved_to_recycle_bin ? "true" : "false")
         << ",\"shellAborted\":" << (record.result.shell_operation_aborted ? "true" : "false")
         << ",\"win32Error\":" << record.result.error_code
         << ",\"shellError\":" << static_cast<std::int64_t>(record.result.shell_error)
         << ",\"message\":\"" << message << "\"}\n";

    std::ofstream output(audit_log_path, std::ios::binary | std::ios::app);
    if (!output) {
        error_message = Text(TextId::CoreCleanupAuditAppendFailed);
        return false;
    }
    output << line.str();
    output.flush();
    if (!output) {
        error_message = Text(TextId::CoreCleanupAuditWriteFailed);
        return false;
    }
    return true;
}

RecycleBinCleanupResult ExecuteRecycleBinCleanup(
    const RecycleBinCleanupItem& item,
    const std::filesystem::path& audit_log_path,
    const RecycleBinAuditContext& audit_context,
    const std::stop_token stop_token) {
    RecycleBinCleanupResult result = PreflightRecycleBinCleanup(item, stop_token);
    std::wstring audit_error;
    if (result.ReadyForRecycle() && !EnsureAuditLogReady(audit_log_path, audit_error)) {
        SetFailure(result, RecycleBinCleanupStatus::AuditFailure, ERROR_WRITE_FAULT, std::move(audit_error));
    }
    if (result.ReadyForRecycle()) {
        const FileIdentity preflight_identity = result.actual_identity;
        const FileIdentity retained_preflight_identity = result.retained_actual_identity;
        result = RecycleOneLocalFile(item.file.path);
        result.actual_identity = preflight_identity;
        result.retained_actual_identity = retained_preflight_identity;
    }

    RecycleBinAuditRecord record{};
    record.recorded_at = std::chrono::system_clock::now();
    record.context = audit_context;
    record.item = item;
    record.result = result;
    if (AppendRecycleBinAuditRecord(audit_log_path, record, audit_error)) {
        result.audit_written = true;
    } else {
        result.message += L" ";
        result.message += audit_error.empty()
            ? Text(TextId::CoreCleanupAuditAppendResultFailed)
            : audit_error;
    }
    return result;
}

} // namespace everytwins
