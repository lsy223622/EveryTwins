#include "everytwins/byte_comparator.h"
#include "everytwins/localization.h"

#include "file_identity_internal.h"
#include "win32_internal.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

namespace everytwins {
namespace {

constexpr std::uint32_t kMaximumReadBufferBytes = 16U * 1024U * 1024U;

void SetFailure(
    ByteComparisonResult& result,
    const ByteComparisonStatus status,
    const DWORD error_code,
    std::wstring message,
    const ByteComparisonFailedSide failed_side = ByteComparisonFailedSide::None) {
    result.status = status;
    result.failed_side = failed_side;
    result.error_code = error_code;
    result.message = std::move(message);
}

ByteComparisonStatus StatusForFileError(const DWORD error_code) {
    switch (error_code) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_NAME:
    case ERROR_INVALID_HANDLE:
        return ByteComparisonStatus::Unavailable;
    case ERROR_ACCESS_DENIED:
    case ERROR_PRIVILEGE_NOT_HELD:
        return ByteComparisonStatus::AccessDenied;
    default:
        return ByteComparisonStatus::IoError;
    }
}

void SetFileError(
    ByteComparisonResult& result,
    const DWORD error_code,
    const wchar_t* operation,
    const ByteComparisonFailedSide failed_side) {
    const ByteComparisonStatus status = StatusForFileError(error_code);
    const TextId message_id = status == ByteComparisonStatus::AccessDenied
        ? TextId::CoreWin32AccessDeniedTemplate
        : status == ByteComparisonStatus::Unavailable
            ? TextId::CoreWin32UnavailableTemplate
            : TextId::CoreWin32IoTemplate;
    SetFailure(
        result,
        status,
        error_code,
        FormatText(message_id, {operation, std::to_wstring(error_code)}),
        failed_side);
}

bool ReadAndCheckIdentity(
    const HANDLE handle,
    const FileMetadata& candidate,
    const FileIdentity* expected_identity,
    FileIdentity& actual,
    ByteComparisonResult& result,
    const wchar_t* operation,
    const ByteComparisonFailedSide side) {
    DWORD identity_error{};
    const FileIdentityReadStatus status = ReadFileIdentity(handle, actual, identity_error);
    if (status == FileIdentityReadStatus::Unsupported) {
        SetFailure(
            result,
            ByteComparisonStatus::UnsupportedFile,
            identity_error,
            FormatText(TextId::CoreCandidateDirectoryTemplate, {operation}),
            side);
        return false;
    }
    if (status == FileIdentityReadStatus::Failed) {
        SetFileError(result, identity_error, operation, side);
        return false;
    }
    if (actual.size != candidate.size || !detail::IsSameFileTime(actual.modified_time, candidate.modified_time)) {
        SetFailure(
            result,
            ByteComparisonStatus::ChangedDuringScan,
            ERROR_FILE_INVALID,
            Text(TextId::CoreByteChangedIndexed),
            side);
        return false;
    }
    if (expected_identity != nullptr && !actual.IsSameFileVersion(*expected_identity)) {
        SetFailure(
            result,
            ByteComparisonStatus::ChangedDuringScan,
            ERROR_FILE_INVALID,
            Text(TextId::CoreByteChangedAfterFullHash),
            side);
        return false;
    }
    return true;
}

bool ReadExact(
    const HANDLE handle,
    std::uint8_t* buffer,
    const DWORD requested_bytes,
    DWORD& total_read,
    DWORD& out_error) {
    total_read = 0U;
    while (total_read < requested_bytes) {
        DWORD chunk_read{};
        if (!::ReadFile(
                handle,
                buffer + total_read,
                requested_bytes - total_read,
                &chunk_read,
                nullptr)) {
            out_error = ::GetLastError();
            return false;
        }
        if (chunk_read == 0U) {
            break;
        }
        total_read += chunk_read;
    }
    out_error = ERROR_SUCCESS;
    return true;
}

} // namespace

ByteComparator::ByteComparator(ByteComparisonOptions options)
    : options_(std::move(options)) {
}

ByteComparisonResult ByteComparator::Compare(
    const FileMetadata& first,
    const FileMetadata& second,
    const std::stop_token stop_token,
    const ByteComparisonProgressCallback& progress_callback) const {
    return CompareInternal(first, nullptr, second, nullptr, stop_token, progress_callback);
}

ByteComparisonResult ByteComparator::Compare(
    const FileMetadata& first,
    const FileIdentity& expected_first_identity,
    const FileMetadata& second,
    const FileIdentity& expected_second_identity,
    const std::stop_token stop_token,
    const ByteComparisonProgressCallback& progress_callback) const {
    return CompareInternal(
        first,
        &expected_first_identity,
        second,
        &expected_second_identity,
        stop_token,
        progress_callback);
}

ByteComparisonResult ByteComparator::CompareInternal(
    const FileMetadata& first,
    const FileIdentity* expected_first_identity,
    const FileMetadata& second,
    const FileIdentity* expected_second_identity,
    const std::stop_token stop_token,
    const ByteComparisonProgressCallback& progress_callback) const {
    ByteComparisonResult result{};
    if (first.path.empty() || second.path.empty() || options_.read_buffer_bytes == 0U ||
        options_.read_buffer_bytes > kMaximumReadBufferBytes ||
        first.size != second.size ||
        (expected_first_identity != nullptr && expected_second_identity != nullptr &&
         expected_first_identity->size != expected_second_identity->size)) {
        SetFailure(
            result,
            ByteComparisonStatus::InvalidOptions,
            ERROR_INVALID_PARAMETER,
            Text(TextId::CoreByteInvalidOptions));
        return result;
    }
    if (stop_token.stop_requested()) {
        SetFailure(result, ByteComparisonStatus::Cancelled, ERROR_CANCELLED, Text(TextId::CoreByteCancelled));
        return result;
    }

    const auto open_candidate = [](const std::filesystem::path& path) {
        const std::wstring open_path = detail::ToExtendedLengthPath(path);
        return ::CreateFileW(
            open_path.c_str(),
            GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT,
            nullptr);
    };

    const HANDLE opened_first = open_candidate(first.path);
    if (opened_first == INVALID_HANDLE_VALUE) {
        SetFileError(result, ::GetLastError(), Text(TextId::CoreByteOpenFirst), ByteComparisonFailedSide::First);
        return result;
    }
    const detail::ScopedHandle first_file(opened_first);
    const HANDLE opened_second = open_candidate(second.path);
    if (opened_second == INVALID_HANDLE_VALUE) {
        SetFileError(result, ::GetLastError(), Text(TextId::CoreByteOpenSecond), ByteComparisonFailedSide::Second);
        return result;
    }
    const detail::ScopedHandle second_file(opened_second);

    if (!ReadAndCheckIdentity(
            first_file.Get(),
            first,
            expected_first_identity,
            result.first_initial_identity,
            result,
            Text(TextId::CoreByteReadFirstIdentity),
            ByteComparisonFailedSide::First) ||
        !ReadAndCheckIdentity(
            second_file.Get(),
            second,
            expected_second_identity,
            result.second_initial_identity,
            result,
            Text(TextId::CoreByteReadSecondIdentity),
            ByteComparisonFailedSide::Second)) {
        return result;
    }

    std::vector<std::uint8_t> first_buffer;
    std::vector<std::uint8_t> second_buffer;
    const std::size_t buffer_size = static_cast<std::size_t>(std::max<std::uint64_t>(
        1U,
        std::min<std::uint64_t>(options_.read_buffer_bytes, first.size)));
    try {
        first_buffer.resize(buffer_size);
        second_buffer.resize(buffer_size);
    } catch (...) {
        SetFailure(
            result,
            ByteComparisonStatus::IoError,
            ERROR_NOT_ENOUGH_MEMORY,
            Text(TextId::CoreByteAllocateBuffers));
        return result;
    }

    if (progress_callback && !progress_callback(0U, first.size)) {
        SetFailure(
            result,
            ByteComparisonStatus::Cancelled,
            ERROR_CANCELLED,
            Text(TextId::CoreByteCancelledByProgress));
        return result;
    }

    bool difference_found{};
    while (result.bytes_compared < first.size) {
        if (stop_token.stop_requested()) {
            SetFailure(result, ByteComparisonStatus::Cancelled, ERROR_CANCELLED, Text(TextId::CoreByteCancelled));
            return result;
        }
        const std::uint64_t remaining = first.size - result.bytes_compared;
        const DWORD request = static_cast<DWORD>(std::min<std::uint64_t>(remaining, first_buffer.size()));
        DWORD first_read{};
        DWORD read_error{};
        if (!ReadExact(first_file.Get(), first_buffer.data(), request, first_read, read_error)) {
            SetFileError(result, read_error, Text(TextId::CoreByteReadFirst), ByteComparisonFailedSide::First);
            return result;
        }
        if (first_read < request) {
            SetFailure(
                result,
                ByteComparisonStatus::ChangedDuringScan,
                ERROR_HANDLE_EOF,
                Text(TextId::CoreByteEndedOrChanged),
                ByteComparisonFailedSide::First);
            return result;
        }

        DWORD second_read{};
        if (!ReadExact(second_file.Get(), second_buffer.data(), request, second_read, read_error)) {
            SetFileError(result, read_error, Text(TextId::CoreByteReadSecond), ByteComparisonFailedSide::Second);
            return result;
        }
        if (second_read < request) {
            SetFailure(
                result,
                ByteComparisonStatus::ChangedDuringScan,
                ERROR_HANDLE_EOF,
                Text(TextId::CoreByteEndedOrChanged),
                ByteComparisonFailedSide::Second);
            return result;
        }

        result.bytes_compared += first_read;
        if (std::memcmp(first_buffer.data(), second_buffer.data(), first_read) != 0) {
            difference_found = true;
            break;
        }
        if (progress_callback && !progress_callback(result.bytes_compared, first.size)) {
            SetFailure(
                result,
                ByteComparisonStatus::Cancelled,
                ERROR_CANCELLED,
                Text(TextId::CoreByteCancelledByProgress));
            return result;
        }
    }

    if (!ReadAndCheckIdentity(
            first_file.Get(),
            first,
            expected_first_identity,
            result.first_final_identity,
            result,
            Text(TextId::CoreByteRecheckFirstIdentity),
            ByteComparisonFailedSide::First) ||
        !ReadAndCheckIdentity(
            second_file.Get(),
            second,
            expected_second_identity,
            result.second_final_identity,
            result,
            Text(TextId::CoreByteRecheckSecondIdentity),
            ByteComparisonFailedSide::Second)) {
        return result;
    }

    if (!result.first_initial_identity.IsSameFileVersion(result.first_final_identity) ||
        !result.second_initial_identity.IsSameFileVersion(result.second_final_identity)) {
        SetFailure(
            result,
            ByteComparisonStatus::ChangedDuringScan,
            ERROR_FILE_INVALID,
            Text(TextId::CoreByteChangedDuring));
        return result;
    }

    result.contents_equal = !difference_found && result.bytes_compared == first.size;
    result.status = ByteComparisonStatus::Success;
    result.error_code = ERROR_SUCCESS;
    result.message.clear();
    return result;
}

} // namespace everytwins
