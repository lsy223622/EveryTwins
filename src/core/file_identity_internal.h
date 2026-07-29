#pragma once

#include "everytwins/file_identity.h"

namespace everytwins {

enum class FileIdentityReadStatus {
    Success,
    Unsupported,
    Failed,
};

FileIdentityReadStatus ReadFileIdentity(
    HANDLE handle,
    FileIdentity& identity,
    DWORD& error_code);

} // namespace everytwins
