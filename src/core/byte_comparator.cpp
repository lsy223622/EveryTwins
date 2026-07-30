#include "everytwins/byte_comparator.h"

#include "file_identity_internal.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

namespace everytwins {
namespace {

constexpr std::uint32_t kMaximumReadBufferBytes = 16U * 1024U * 1024U;

class ScopedHandle final {
public:
    explicit ScopedHandle(const HANDLE handle) noexcept
        : handle_(handle) {
    }

    ~ScopedHandle() {
        if (handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr) {
            ::CloseHandle(handle_);
        }
    }

    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;

    [[nodiscard]] HANDLE get() const noexcept {
        return handle_;
    }

private:
    HANDLE handle_{};
};

void SetFailure(
    ByteComparisonResult& result,
    const ByteComparisonStatus status,
    const DWORD error_code,
    std::wstring message) {
    result.status = status;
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
    const wchar_t* operation) {
    const ByteComparisonStatus status = StatusForFileError(error_code);
    const std::wstring prefix = status == ByteComparisonStatus::AccessDenied
        ? L"Access was denied while "
        : status == ByteComparisonStatus::Unavailable
            ? L"The candidate became unavailable while "
            : L"I/O failed while ";
    SetFailure(
        result,
        status,
        error_code,
        prefix + operation + L". Win32 error " + std::to_wstring(error_code) + L".");
}

bool IsSameFileTime(const FILETIME& left, const FILETIME& right) {
    return left.dwLowDateTime == right.dwLowDateTime &&
           left.dwHighDateTime == right.dwHighDateTime;
}

bool ReadAndCheckIdentity(
    const HANDLE handle,
    const FileMetadata& candidate,
    const FileIdentity* expected_identity,
    FileIdentity& actual,
    ByteComparisonResult& result,
    const wchar_t* operation) {
    DWORD identity_error{};
    const FileIdentityReadStatus status = ReadFileIdentity(handle, actual, identity_error);
    if (status == FileIdentityReadStatus::Unsupported) {
        SetFailure(
            result,
            ByteComparisonStatus::UnsupportedFile,
            identity_error,
            std::wstring(L"A candidate is a directory or reparse point while ") + operation + L".");
        return false;
    }
    if (status == FileIdentityReadStatus::Failed) {
        SetFileError(result, identity_error, operation);
        return false;
    }
    if (actual.size != candidate.size || !IsSameFileTime(actual.modified_time, candidate.modified_time)) {
        SetFailure(
            result,
            ByteComparisonStatus::ChangedDuringScan,
            ERROR_FILE_INVALID,
            L"A candidate changed or was replaced since it was indexed by Everything.");
        return false;
    }
    if (expected_identity != nullptr && !actual.IsSameFileVersion(*expected_identity)) {
        SetFailure(
            result,
            ByteComparisonStatus::ChangedDuringScan,
            ERROR_FILE_INVALID,
            L"A candidate changed or was replaced since complete BLAKE3 verification.");
        return false;
    }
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
            L"Invalid byte-comparison options or candidates.");
        return result;
    }
    if (stop_token.stop_requested()) {
        SetFailure(result, ByteComparisonStatus::Cancelled, ERROR_CANCELLED, L"Byte comparison was cancelled.");
        return result;
    }

    const auto open_candidate = [](const std::filesystem::path& path) {
        return ::CreateFileW(
            path.c_str(),
            GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT,
            nullptr);
    };

    const HANDLE opened_first = open_candidate(first.path);
    if (opened_first == INVALID_HANDLE_VALUE) {
        SetFileError(result, ::GetLastError(), L"opening the first candidate for byte comparison");
        return result;
    }
    const ScopedHandle first_file(opened_first);
    const HANDLE opened_second = open_candidate(second.path);
    if (opened_second == INVALID_HANDLE_VALUE) {
        SetFileError(result, ::GetLastError(), L"opening the second candidate for byte comparison");
        return result;
    }
    const ScopedHandle second_file(opened_second);

    if (!ReadAndCheckIdentity(
            first_file.get(),
            first,
            expected_first_identity,
            result.first_initial_identity,
            result,
            L"reading the first candidate identity for byte comparison") ||
        !ReadAndCheckIdentity(
            second_file.get(),
            second,
            expected_second_identity,
            result.second_initial_identity,
            result,
            L"reading the second candidate identity for byte comparison")) {
        return result;
    }

    std::vector<std::uint8_t> first_buffer;
    std::vector<std::uint8_t> second_buffer;
    try {
        first_buffer.resize(options_.read_buffer_bytes);
        second_buffer.resize(options_.read_buffer_bytes);
    } catch (...) {
        SetFailure(
            result,
            ByteComparisonStatus::IoError,
            ERROR_NOT_ENOUGH_MEMORY,
            L"Could not allocate byte-comparison buffers.");
        return result;
    }

    if (progress_callback && !progress_callback(0U, first.size)) {
        SetFailure(
            result,
            ByteComparisonStatus::Cancelled,
            ERROR_CANCELLED,
            L"Byte comparison was cancelled by the progress callback.");
        return result;
    }

    bool difference_found{};
    while (result.bytes_compared < first.size) {
        if (stop_token.stop_requested()) {
            SetFailure(result, ByteComparisonStatus::Cancelled, ERROR_CANCELLED, L"Byte comparison was cancelled.");
            return result;
        }
        const std::uint64_t remaining = first.size - result.bytes_compared;
        const DWORD request = static_cast<DWORD>(std::min<std::uint64_t>(remaining, first_buffer.size()));
        DWORD first_read{};
        if (!::ReadFile(first_file.get(), first_buffer.data(), request, &first_read, nullptr)) {
            SetFileError(result, ::GetLastError(), L"reading the first candidate for byte comparison");
            return result;
        }
        DWORD second_read{};
        if (!::ReadFile(second_file.get(), second_buffer.data(), request, &second_read, nullptr)) {
            SetFileError(result, ::GetLastError(), L"reading the second candidate for byte comparison");
            return result;
        }
        if (first_read == 0U || second_read == 0U || first_read != second_read) {
            SetFailure(
                result,
                ByteComparisonStatus::ChangedDuringScan,
                ERROR_HANDLE_EOF,
                L"A candidate ended or changed during byte comparison.");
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
                L"Byte comparison was cancelled by the progress callback.");
            return result;
        }
    }

    if (!ReadAndCheckIdentity(
            first_file.get(),
            first,
            expected_first_identity,
            result.first_final_identity,
            result,
            L"rechecking the first candidate identity after byte comparison") ||
        !ReadAndCheckIdentity(
            second_file.get(),
            second,
            expected_second_identity,
            result.second_final_identity,
            result,
            L"rechecking the second candidate identity after byte comparison")) {
        return result;
    }

    if (!result.first_initial_identity.IsSameFileVersion(result.first_final_identity) ||
        !result.second_initial_identity.IsSameFileVersion(result.second_final_identity)) {
        SetFailure(
            result,
            ByteComparisonStatus::ChangedDuringScan,
            ERROR_FILE_INVALID,
            L"A candidate changed during byte comparison.");
        return result;
    }

    result.contents_equal = !difference_found && result.bytes_compared == first.size;
    result.status = ByteComparisonStatus::Success;
    result.error_code = ERROR_SUCCESS;
    result.message.clear();
    return result;
}

} // namespace everytwins
