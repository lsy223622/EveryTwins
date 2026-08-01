#include "everytwins/file_identity.h"

#include "file_identity_internal.h"

#include <algorithm>

namespace everytwins {

FileIdentityReadStatus ReadFileIdentity(
    const HANDLE handle,
    FileIdentity& identity,
    DWORD& error_code) {
    FILE_BASIC_INFO basic_info{};
    if (!::GetFileInformationByHandleEx(
            handle,
            FileBasicInfo,
            &basic_info,
            static_cast<DWORD>(sizeof(basic_info)))) {
        error_code = ::GetLastError();
        return FileIdentityReadStatus::Failed;
    }

    FILE_STANDARD_INFO standard_info{};
    if (!::GetFileInformationByHandleEx(
            handle,
            FileStandardInfo,
            &standard_info,
            static_cast<DWORD>(sizeof(standard_info)))) {
        error_code = ::GetLastError();
        return FileIdentityReadStatus::Failed;
    }

    if (standard_info.Directory ||
        (basic_info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0U) {
        error_code = ERROR_NOT_SUPPORTED;
        return FileIdentityReadStatus::Unsupported;
    }

    FILE_ID_INFO id_info{};
    if (!::GetFileInformationByHandleEx(
            handle,
            FileIdInfo,
            &id_info,
            static_cast<DWORD>(sizeof(id_info)))) {
        error_code = ::GetLastError();
        return FileIdentityReadStatus::Failed;
    }

    if (standard_info.EndOfFile.QuadPart < 0 || standard_info.AllocationSize.QuadPart < 0 ||
        standard_info.NumberOfLinks == 0U || basic_info.LastWriteTime.QuadPart < 0) {
        error_code = ERROR_INVALID_DATA;
        return FileIdentityReadStatus::Failed;
    }

    identity = {};
    identity.size = static_cast<std::uint64_t>(standard_info.EndOfFile.QuadPart);
    identity.allocation_size = static_cast<std::uint64_t>(standard_info.AllocationSize.QuadPart);
    identity.link_count = standard_info.NumberOfLinks;
    const ULARGE_INTEGER modified_time = {
        static_cast<DWORD>(basic_info.LastWriteTime.LowPart),
        static_cast<DWORD>(basic_info.LastWriteTime.HighPart),
    };
    identity.modified_time = FILETIME{modified_time.LowPart, modified_time.HighPart};
    identity.volume_serial = id_info.VolumeSerialNumber;
    std::copy(
        std::begin(id_info.FileId.Identifier),
        std::end(id_info.FileId.Identifier),
        identity.file_id.begin());
    error_code = ERROR_SUCCESS;
    return FileIdentityReadStatus::Success;
}

bool FileIdentity::IsSameFileVersion(const FileIdentity& other) const noexcept {
    return size == other.size &&
           modified_time.dwLowDateTime == other.modified_time.dwLowDateTime &&
           modified_time.dwHighDateTime == other.modified_time.dwHighDateTime &&
           volume_serial == other.volume_serial &&
           file_id == other.file_id;
}

bool FileIdentity::IsSamePhysicalFile(const FileIdentity& other) const noexcept {
    return volume_serial == other.volume_serial && file_id == other.file_id;
}

} // namespace everytwins
