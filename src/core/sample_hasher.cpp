#include "everytwins/sample_hasher.h"
#include "everytwins/localization.h"

#include "blake3_context.h"
#include "file_identity_internal.h"

#include <algorithm>
#include <array>
#include <limits>
#include <utility>
#include <vector>

namespace everytwins {
namespace {

constexpr std::uint32_t kMaximumSampleBytes = 16U * 1024U * 1024U;
constexpr std::uint32_t kSampleSegmentCount = 5U;
constexpr std::uint64_t kSampleSegmentCount64 = kSampleSegmentCount;

void SetFailure(
    SampleHashResult& result,
    const SampleHashStatus status,
    const DWORD error_code,
    std::wstring message) {
    result.status = status;
    result.error_code = error_code;
    result.message = std::move(message);
}

SampleHashStatus StatusForFileError(const DWORD error_code) {
    switch (error_code) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_NAME:
    case ERROR_INVALID_HANDLE:
        return SampleHashStatus::Unavailable;
    case ERROR_ACCESS_DENIED:
    case ERROR_PRIVILEGE_NOT_HELD:
        return SampleHashStatus::AccessDenied;
    default:
        return SampleHashStatus::IoError;
    }
}

void SetFileError(SampleHashResult& result, const DWORD error_code, const wchar_t* operation) {
    const SampleHashStatus status = StatusForFileError(error_code);
    const TextId message_id = status == SampleHashStatus::AccessDenied
        ? TextId::CoreWin32AccessDeniedTemplate
        : status == SampleHashStatus::Unavailable
            ? TextId::CoreWin32UnavailableTemplate
            : TextId::CoreWin32IoTemplate;
    SetFailure(
        result,
        status,
        error_code,
        FormatText(message_id, {operation, std::to_wstring(error_code)}));
}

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

struct SampleSegment final {
    std::uint64_t offset{};
    std::uint64_t byte_count{};
};

std::vector<SampleSegment> BuildSampleSegments(
    const std::uint64_t file_size,
    const std::uint32_t sample_bytes,
    const std::uint64_t full_read_threshold) {
    if (file_size == 0U || file_size <= full_read_threshold) {
        return {{0U, file_size}};
    }

    const std::uint64_t sample_size = sample_bytes;
    const std::uint64_t max_start = file_size - sample_size;
    std::vector<SampleSegment> segments;
    segments.reserve(kSampleSegmentCount);
    const std::uint64_t max_start_quarter = max_start / 4U;
    const std::uint64_t max_start_remainder = max_start % 4U;
    const std::uint64_t three_quarters =
        max_start_quarter * 3U + (max_start_remainder * 3U) / 4U;
    segments.push_back({0U, sample_size});
    segments.push_back({max_start / 4U, sample_size});
    segments.push_back({max_start / 2U, sample_size});
    segments.push_back({three_quarters, sample_size});
    segments.push_back({max_start, sample_size});
    return segments;
}

void AddUInt64LE(internal::Blake3Context& hash, const std::uint64_t value) {
    std::array<std::uint8_t, sizeof(value)> encoded{};
    for (std::size_t index = 0U; index < encoded.size(); ++index) {
        encoded[index] = static_cast<std::uint8_t>(value >> (index * 8U));
    }
    hash.Add(encoded.data(), encoded.size());
}

void AddSampleDomainAndSize(internal::Blake3Context& hash, const std::uint64_t file_size) {
    hash.Add(SampleHashValue::kTypeId.data(), SampleHashValue::kTypeId.size());
    constexpr std::array<std::uint8_t, 1U> domain_separator = {{0U}};
    hash.Add(domain_separator.data(), domain_separator.size());
    AddUInt64LE(hash, file_size);
}

void AddSampleSegmentHeader(internal::Blake3Context& hash, const SampleSegment& segment) {
    AddUInt64LE(hash, segment.offset);
    AddUInt64LE(hash, segment.byte_count);
}

bool IsSameFileTime(const FILETIME& left, const FILETIME& right) {
    return left.dwLowDateTime == right.dwLowDateTime &&
           left.dwHighDateTime == right.dwHighDateTime;
}

bool ReadAndHashSegment(
    const HANDLE file,
    const SampleSegment& segment,
    internal::Blake3Context& hash,
    const std::stop_token stop_token,
    std::vector<std::uint8_t>& buffer,
    SampleHashResult& result) {
    if (stop_token.stop_requested()) {
        SetFailure(result, SampleHashStatus::Cancelled, ERROR_CANCELLED, Text(TextId::CoreSampleCancelled));
        return false;
    }

    if (segment.offset > static_cast<std::uint64_t>(std::numeric_limits<LONGLONG>::max())) {
        SetFailure(result, SampleHashStatus::IoError, ERROR_INVALID_PARAMETER, Text(TextId::CoreSampleOffsetTooLarge));
        return false;
    }

    LARGE_INTEGER offset{};
    offset.QuadPart = static_cast<LONGLONG>(segment.offset);
    if (!::SetFilePointerEx(file, offset, nullptr, FILE_BEGIN)) {
        SetFileError(result, ::GetLastError(), Text(TextId::CoreSampleSeekRegion));
        return false;
    }

    std::uint64_t remaining = segment.byte_count;
    while (remaining != 0U) {
        if (stop_token.stop_requested()) {
            SetFailure(result, SampleHashStatus::Cancelled, ERROR_CANCELLED, Text(TextId::CoreSampleCancelled));
            return false;
        }

        const DWORD request = static_cast<DWORD>(std::min<std::uint64_t>(remaining, buffer.size()));
        DWORD bytes_read{};
        if (!::ReadFile(file, buffer.data(), request, &bytes_read, nullptr)) {
            SetFileError(result, ::GetLastError(), Text(TextId::CoreSampleReadRegion));
            return false;
        }
        if (bytes_read == 0U) {
            SetFailure(result, SampleHashStatus::ChangedDuringScan, ERROR_HANDLE_EOF, Text(TextId::CoreSampleEnded));
            return false;
        }
        hash.Add(buffer.data(), bytes_read);
        result.bytes_read += bytes_read;
        remaining -= bytes_read;
    }
    return true;
}

} // namespace

std::wstring SampleHashValue::ToHex() const {
    constexpr wchar_t digits[] = L"0123456789abcdef";
    std::wstring output;
    output.reserve(bytes.size() * 2U);
    for (const std::uint8_t byte : bytes) {
        output.push_back(digits[(byte >> 4U) & 0x0fU]);
        output.push_back(digits[byte & 0x0fU]);
    }
    return output;
}

SampleHasher::SampleHasher(SampleHashOptions options)
    : options_(std::move(options)) {
}

SampleHashResult SampleHasher::Hash(
    const std::filesystem::path& path,
    const std::uint64_t expected_size,
    const std::stop_token stop_token) const {
    return HashInternal(path, expected_size, nullptr, stop_token);
}

SampleHashResult SampleHasher::Hash(
    const FileMetadata& candidate,
    const std::stop_token stop_token) const {
    return HashInternal(
        candidate.path,
        candidate.size,
        &candidate.modified_time,
        stop_token);
}

SampleHashResult SampleHasher::HashInternal(
    const std::filesystem::path& path,
    const std::uint64_t expected_size,
    const FILETIME* expected_modified_time,
    const std::stop_token stop_token) const {
    SampleHashResult result{};
    if (path.empty() || options_.sample_bytes == 0U ||
        options_.sample_bytes > kMaximumSampleBytes) {
        SetFailure(result, SampleHashStatus::InvalidOptions, ERROR_INVALID_PARAMETER, Text(TextId::CoreSampleInvalidOptions));
        return result;
    }

    const std::uint64_t minimum_threshold =
        static_cast<std::uint64_t>(options_.sample_bytes) * kSampleSegmentCount64;
    const StorageClass storage_class = StorageClassifier::Classify(path);
    result.storage_class = storage_class;
    const std::uint64_t full_read_threshold = options_.full_read_threshold_override.value_or(
        StorageClassifier::FullReadThreshold(storage_class));
    if (full_read_threshold < minimum_threshold) {
        SetFailure(result, SampleHashStatus::InvalidOptions, ERROR_INVALID_PARAMETER, Text(TextId::CoreSampleThresholdInvalid));
        return result;
    }
    result.coverage = expected_size <= full_read_threshold
        ? HashCoverage::Full
        : HashCoverage::Sampled;

    if (stop_token.stop_requested()) {
        SetFailure(result, SampleHashStatus::Cancelled, ERROR_CANCELLED, Text(TextId::CoreSampleCancelled));
        return result;
    }

    const DWORD scan_hint = result.coverage == HashCoverage::Full
        ? FILE_FLAG_SEQUENTIAL_SCAN
        : FILE_FLAG_RANDOM_ACCESS;
    const HANDLE opened_file = ::CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | scan_hint | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (opened_file == INVALID_HANDLE_VALUE) {
        SetFileError(result, ::GetLastError(), Text(TextId::CoreSampleOpenCandidate));
        return result;
    }
    const ScopedHandle file(opened_file);

    DWORD identity_error{};
    const FileIdentityReadStatus initial_status = ReadFileIdentity(file.get(), result.initial_identity, identity_error);
    if (initial_status == FileIdentityReadStatus::Unsupported) {
        SetFailure(
            result,
            SampleHashStatus::UnsupportedFile,
            identity_error,
            FormatText(TextId::CoreCandidateDirectoryTemplate, {Text(TextId::CoreSampleOpenCandidate)}));
        return result;
    }
    if (initial_status == FileIdentityReadStatus::Failed) {
        SetFileError(result, identity_error, Text(TextId::CoreSampleReadIdentity));
        return result;
    }
    if (result.initial_identity.size != expected_size) {
        SetFailure(result, SampleHashStatus::ChangedDuringScan, ERROR_FILE_INVALID, Text(TextId::CoreFullChangedBeforeHash));
        return result;
    }
    if (expected_modified_time != nullptr &&
        !IsSameFileTime(result.initial_identity.modified_time, *expected_modified_time)) {
        SetFailure(result, SampleHashStatus::ChangedDuringScan, ERROR_FILE_INVALID, Text(TextId::CoreFullModifiedBeforeHash));
        return result;
    }

    internal::Blake3Context hash;
    std::vector<std::uint8_t> buffer;
    try {
        buffer.resize(options_.sample_bytes);
    } catch (...) {
        SetFailure(result, SampleHashStatus::IoError, ERROR_NOT_ENOUGH_MEMORY, Text(TextId::CoreSampleAllocateBuffer));
        return result;
    }

    const std::vector<SampleSegment> segments = BuildSampleSegments(
        result.initial_identity.size,
        options_.sample_bytes,
        full_read_threshold);
    if (result.coverage == HashCoverage::Full) {
        if (!segments.empty() && !ReadAndHashSegment(file.get(), segments.front(), hash, stop_token, buffer, result)) {
            return result;
        }
    } else {
        AddSampleDomainAndSize(hash, result.initial_identity.size);
        for (const SampleSegment& segment : segments) {
            AddSampleSegmentHeader(hash, segment);
            if (!ReadAndHashSegment(file.get(), segment, hash, stop_token, buffer, result)) {
                return result;
            }
        }
    }

    DWORD final_identity_error{};
    const FileIdentityReadStatus final_status = ReadFileIdentity(file.get(), result.final_identity, final_identity_error);
    if (final_status == FileIdentityReadStatus::Unsupported) {
        SetFailure(
            result,
            SampleHashStatus::UnsupportedFile,
            final_identity_error,
            FormatText(TextId::CoreCandidateDirectoryTemplate, {Text(TextId::CoreSampleRecheckIdentity)}));
        return result;
    }
    if (final_status == FileIdentityReadStatus::Failed) {
        SetFileError(result, final_identity_error, Text(TextId::CoreSampleRecheckIdentity));
        return result;
    }
    if (!result.initial_identity.IsSameFileVersion(result.final_identity)) {
        SetFailure(result, SampleHashStatus::ChangedDuringScan, ERROR_FILE_INVALID, Text(TextId::CoreSampleChangedDuring));
        return result;
    }

    result.fingerprint.bytes = hash.Finish();
    result.status = SampleHashStatus::Success;
    result.error_code = ERROR_SUCCESS;
    result.message.clear();
    return result;
}

} // namespace everytwins
