#include "everytwins/storage_class.h"

#include "win32_internal.h"

#include <windows.h>
#include <winioctl.h>

#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace everytwins {
namespace {

std::wstring NormalizeRoot(const std::wstring& root) {
    return detail::LowercaseInvariant(root);
}

std::wstring VolumeRootForPath(const std::filesystem::path& path) {
    const std::wstring extended = detail::ToExtendedLengthPath(path);
    if (extended.size() < MAX_PATH) {
        wchar_t stack_buffer[MAX_PATH]{};
        if (::GetVolumePathNameW(extended.c_str(), stack_buffer, MAX_PATH)) {
            return std::wstring(stack_buffer);
        }
    } else {
        std::vector<wchar_t> buffer(extended.size() + 2U);
        if (::GetVolumePathNameW(
                extended.c_str(),
                buffer.data(),
                static_cast<DWORD>(buffer.size()))) {
            return std::wstring(buffer.data());
        }
    }
    return path.root_path().native();
}

StorageClass DetectStorageClass(const std::wstring& root) {
    if (root.empty()) {
        return StorageClass::Unknown;
    }

    const UINT drive_type = ::GetDriveTypeW(root.c_str());
    if (drive_type == DRIVE_REMOTE) {
        return StorageClass::Network;
    }
    if (drive_type != DRIVE_FIXED || root.size() < 2U || root[1U] != L':') {
        return StorageClass::Unknown;
    }

    const std::wstring volume_path = L"\\\\.\\" + root.substr(0U, 2U);
    const HANDLE volume = ::CreateFileW(
        volume_path.c_str(),
        0U,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        0U,
        nullptr);
    if (volume == INVALID_HANDLE_VALUE) {
        return StorageClass::Unknown;
    }

    STORAGE_PROPERTY_QUERY query{};
    query.PropertyId = StorageDeviceSeekPenaltyProperty;
    query.QueryType = PropertyStandardQuery;
    DEVICE_SEEK_PENALTY_DESCRIPTOR descriptor{};
    DWORD returned_bytes{};
    const BOOL succeeded = ::DeviceIoControl(
        volume,
        IOCTL_STORAGE_QUERY_PROPERTY,
        &query,
        static_cast<DWORD>(sizeof(query)),
        &descriptor,
        static_cast<DWORD>(sizeof(descriptor)),
        &returned_bytes,
        nullptr);
    ::CloseHandle(volume);

    if (!succeeded || returned_bytes < sizeof(descriptor)) {
        return StorageClass::Unknown;
    }
    return descriptor.IncursSeekPenalty
        ? StorageClass::LocalSeekPenalty
        : StorageClass::LocalNoSeekPenalty;
}

struct StorageClassCache final {
    std::mutex mutex{};
    std::map<std::wstring, StorageClass> entries{};
};

StorageClassCache& GetCache() {
    static StorageClassCache cache;
    return cache;
}

} // namespace

StorageClass StorageClassifier::Classify(const std::filesystem::path& path) {
    const std::wstring root = NormalizeRoot(VolumeRootForPath(path));
    if (root.empty()) {
        return StorageClass::Unknown;
    }

    StorageClassCache& cache = GetCache();
    {
        const std::lock_guard lock(cache.mutex);
        const auto found = cache.entries.find(root);
        if (found != cache.entries.end()) {
            return found->second;
        }
    }

    const StorageClass detected = DetectStorageClass(root);
    {
        const std::lock_guard lock(cache.mutex);
        const auto [entry, inserted] = cache.entries.emplace(root, detected);
        return inserted ? detected : entry->second;
    }
}

std::uint64_t StorageClassifier::FullReadThreshold(const StorageClass storage_class) noexcept {
    switch (storage_class) {
    case StorageClass::LocalNoSeekPenalty:
        return 4ULL * 1024ULL * 1024ULL;
    case StorageClass::LocalSeekPenalty:
        return 32ULL * 1024ULL * 1024ULL;
    case StorageClass::Network:
        return 64ULL * 1024ULL * 1024ULL;
    case StorageClass::Unknown:
        return 32ULL * 1024ULL * 1024ULL;
    }
    return 32ULL * 1024ULL * 1024ULL;
}

} // namespace everytwins
