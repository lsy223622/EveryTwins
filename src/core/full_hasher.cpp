#include "everytwins/full_hasher.h"
#include "everytwins/localization.h"

#include "blake3_context.h"
#include "file_identity_internal.h"
#include "win32_internal.h"

#include <algorithm>
#include <limits>
#include <utility>
#include <vector>

namespace everytwins {
namespace {

constexpr std::uint32_t kMaximumReadBufferBytes = 16U * 1024U * 1024U;

void SetFailure(
    FullHashResult& result,
    const FullHashStatus status,
    const DWORD error_code,
    std::wstring message) {
    result.status = status;
    result.error_code = error_code;
    result.message = std::move(message);
}

FullHashStatus StatusForFileError(const DWORD error_code) {
    switch (error_code) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_NAME:
    case ERROR_INVALID_HANDLE:
        return FullHashStatus::Unavailable;
    case ERROR_ACCESS_DENIED:
    case ERROR_PRIVILEGE_NOT_HELD:
        return FullHashStatus::AccessDenied;
    default:
        return FullHashStatus::IoError;
    }
}

void SetFileError(FullHashResult& result, const DWORD error_code, const wchar_t* operation) {
    const FullHashStatus status = StatusForFileError(error_code);
    const TextId message_id = status == FullHashStatus::AccessDenied
        ? TextId::CoreWin32AccessDeniedTemplate
        : status == FullHashStatus::Unavailable
            ? TextId::CoreWin32UnavailableTemplate
            : TextId::CoreWin32IoTemplate;
    SetFailure(
        result,
        status,
        error_code,
        FormatText(message_id, {operation, std::to_wstring(error_code)}));
}

} // namespace

std::wstring FullHashValue::ToHex() const {
    return detail::ToHex(bytes);
}

FullFileHasher::FullFileHasher(FullHashOptions options)
    : options_(std::move(options)) {
}

FullHashResult FullFileHasher::Hash(
    const std::filesystem::path& path,
    const std::uint64_t expected_size,
    const std::stop_token stop_token,
    const FullHashProgressCallback& progress_callback) const {
    return HashInternal(path, expected_size, nullptr, stop_token, progress_callback);
}

FullHashResult FullFileHasher::Hash(
    const FileMetadata& candidate,
    const std::stop_token stop_token,
    const FullHashProgressCallback& progress_callback) const {
    return HashInternal(
        candidate.path,
        candidate.size,
        &candidate.modified_time,
        stop_token,
        progress_callback);
}

FullHashResult FullFileHasher::HashInternal(
    const std::filesystem::path& path,
    const std::uint64_t expected_size,
    const FILETIME* expected_modified_time,
    const std::stop_token stop_token,
    const FullHashProgressCallback& progress_callback) const {
    FullHashResult result{};
    if (path.empty() || options_.read_buffer_bytes == 0U ||
        options_.read_buffer_bytes > kMaximumReadBufferBytes) {
        SetFailure(result, FullHashStatus::InvalidOptions, ERROR_INVALID_PARAMETER, Text(TextId::CoreFullInvalidOptions));
        return result;
    }
    if (stop_token.stop_requested()) {
        SetFailure(result, FullHashStatus::Cancelled, ERROR_CANCELLED, Text(TextId::CoreFullCancelled));
        return result;
    }

    const std::wstring open_path = detail::ToExtendedLengthPath(path);
    const HANDLE opened_file = ::CreateFileW(
        open_path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (opened_file == INVALID_HANDLE_VALUE) {
        SetFileError(result, ::GetLastError(), Text(TextId::CoreFullOpenCandidate));
        return result;
    }
    const detail::ScopedHandle file(opened_file);

    DWORD identity_error{};
    const FileIdentityReadStatus initial_status = ReadFileIdentity(file.Get(), result.initial_identity, identity_error);
    if (initial_status == FileIdentityReadStatus::Unsupported) {
        SetFailure(
            result,
            FullHashStatus::UnsupportedFile,
            identity_error,
            FormatText(TextId::CoreCandidateDirectoryTemplate, {Text(TextId::CoreFullOpenCandidate)}));
        return result;
    }
    if (initial_status == FileIdentityReadStatus::Failed) {
        SetFileError(result, identity_error, Text(TextId::CoreFullReadIdentity));
        return result;
    }
    if (result.initial_identity.size != expected_size) {
        SetFailure(result, FullHashStatus::ChangedDuringScan, ERROR_FILE_INVALID, Text(TextId::CoreFullChangedBeforeHash));
        return result;
    }
    if (expected_modified_time != nullptr &&
        !detail::IsSameFileTime(result.initial_identity.modified_time, *expected_modified_time)) {
        SetFailure(result, FullHashStatus::ChangedDuringScan, ERROR_FILE_INVALID, Text(TextId::CoreFullModifiedBeforeHash));
        return result;
    }

    std::vector<std::uint8_t> buffer;
    const std::size_t buffer_size = static_cast<std::size_t>(std::max<std::uint64_t>(
        1U,
        std::min<std::uint64_t>(options_.read_buffer_bytes, result.initial_identity.size)));
    try {
        buffer.resize(buffer_size);
    } catch (...) {
        SetFailure(result, FullHashStatus::IoError, ERROR_NOT_ENOUGH_MEMORY, Text(TextId::CoreFullAllocateBuffer));
        return result;
    }

    internal::Blake3Context hasher;
    if (progress_callback && !progress_callback(0U, result.initial_identity.size)) {
        SetFailure(result, FullHashStatus::Cancelled, ERROR_CANCELLED, Text(TextId::CoreFullCancelledByProgress));
        return result;
    }

    while (result.bytes_read < result.initial_identity.size) {
        if (stop_token.stop_requested()) {
            SetFailure(result, FullHashStatus::Cancelled, ERROR_CANCELLED, Text(TextId::CoreFullCancelled));
            return result;
        }

        const std::uint64_t remaining = result.initial_identity.size - result.bytes_read;
        const DWORD request = static_cast<DWORD>(std::min<std::uint64_t>(remaining, buffer.size()));
        DWORD bytes_read{};
        if (!::ReadFile(file.Get(), buffer.data(), request, &bytes_read, nullptr)) {
            SetFileError(result, ::GetLastError(), Text(TextId::CoreFullReadCandidate));
            return result;
        }
        if (bytes_read == 0U) {
            SetFailure(result, FullHashStatus::ChangedDuringScan, ERROR_HANDLE_EOF, Text(TextId::CoreFullEnded));
            return result;
        }

        hasher.Add(buffer.data(), bytes_read);
        result.bytes_read += bytes_read;
        if (progress_callback && !progress_callback(result.bytes_read, result.initial_identity.size)) {
            SetFailure(result, FullHashStatus::Cancelled, ERROR_CANCELLED, Text(TextId::CoreFullCancelledByProgress));
            return result;
        }
    }

    DWORD final_identity_error{};
    const FileIdentityReadStatus final_status = ReadFileIdentity(file.Get(), result.final_identity, final_identity_error);
    if (final_status == FileIdentityReadStatus::Unsupported) {
        SetFailure(
            result,
            FullHashStatus::UnsupportedFile,
            final_identity_error,
            FormatText(TextId::CoreCandidateDirectoryTemplate, {Text(TextId::CoreFullRecheckIdentity)}));
        return result;
    }
    if (final_status == FileIdentityReadStatus::Failed) {
        SetFileError(result, final_identity_error, Text(TextId::CoreFullRecheckIdentity));
        return result;
    }
    if (!result.initial_identity.IsSameFileVersion(result.final_identity)) {
        SetFailure(result, FullHashStatus::ChangedDuringScan, ERROR_FILE_INVALID, Text(TextId::CoreFullChangedDuring));
        return result;
    }

    result.fingerprint.bytes = hasher.Finish();
    result.status = FullHashStatus::Success;
    result.error_code = ERROR_SUCCESS;
    result.message.clear();
    return result;
}

} // namespace everytwins
