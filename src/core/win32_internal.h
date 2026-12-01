#pragma once

#include <windows.h>
#include <objbase.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <span>
#include <string>
#include <string_view>

namespace everytwins::detail {

// Owns a Win32 HANDLE, treating both nullptr and INVALID_HANDLE_VALUE as empty.
class ScopedHandle final {
public:
    ScopedHandle() = default;
    explicit ScopedHandle(const HANDLE handle) noexcept : handle_(handle) {}
    ~ScopedHandle() {
        Reset();
    }

    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;

    ScopedHandle(ScopedHandle&& other) noexcept : handle_(other.handle_) {
        other.handle_ = INVALID_HANDLE_VALUE;
    }

    ScopedHandle& operator=(ScopedHandle&& other) noexcept {
        if (this != &other) {
            Reset();
            handle_ = other.handle_;
            other.handle_ = INVALID_HANDLE_VALUE;
        }
        return *this;
    }

    [[nodiscard]] HANDLE Get() const noexcept {
        return handle_;
    }

    [[nodiscard]] bool Valid() const noexcept {
        return handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE;
    }

    void Reset(const HANDLE handle = INVALID_HANDLE_VALUE) noexcept {
        if (Valid()) {
            ::CloseHandle(handle_);
        }
        handle_ = handle;
    }

private:
    HANDLE handle_{INVALID_HANDLE_VALUE};
};

// Initializes STA COM for Shell APIs (IFileOperation, SHCreateItemFromParsingName,
// IFileOpenDialog). If the thread is already initialized in an apartment (including
// RPC_E_CHANGED_MODE), Succeeded() returns true without calling CoUninitialize().
class ScopedComInitialization final {
public:
    ScopedComInitialization() noexcept {
        hr_ = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (hr_ == S_OK || hr_ == S_FALSE) {
            initialized_ = true;
        }
    }

    ~ScopedComInitialization() {
        if (initialized_) {
            ::CoUninitialize();
        }
    }

    ScopedComInitialization(const ScopedComInitialization&) = delete;
    ScopedComInitialization& operator=(const ScopedComInitialization&) = delete;

    [[nodiscard]] bool Succeeded() const noexcept {
        return SUCCEEDED(hr_) || hr_ == RPC_E_CHANGED_MODE;
    }

    [[nodiscard]] HRESULT hr() const noexcept {
        return hr_;
    }

private:
    HRESULT hr_{E_FAIL};
    bool initialized_{false};
};

[[nodiscard]] inline bool IsSameFileTime(
    const FILETIME& left,
    const FILETIME& right) noexcept {
    return left.dwLowDateTime == right.dwLowDateTime &&
           left.dwHighDateTime == right.dwHighDateTime;
}

[[nodiscard]] inline std::wstring ToHex(const std::span<const std::uint8_t> bytes) {
    static constexpr wchar_t kHexDigits[] = L"0123456789abcdef";
    std::wstring result;
    result.reserve(bytes.size() * 2U);
    for (const std::uint8_t byte : bytes) {
        result.push_back(kHexDigits[(byte >> 4U) & 0x0FU]);
        result.push_back(kHexDigits[byte & 0x0FU]);
    }
    return result;
}

[[nodiscard]] inline std::wstring ToHex(const std::array<std::uint8_t, 32>& digest) {
    return ToHex(std::span<const std::uint8_t>(digest.data(), digest.size()));
}

[[nodiscard]] inline bool EqualsOrdinalIgnoreCase(
    const std::wstring_view left,
    const std::wstring_view right) noexcept {
    if (left.size() != right.size()) {
        return false;
    }
    if (left.empty()) {
        return true;
    }
    return ::CompareStringOrdinal(
               left.data(),
               static_cast<int>(left.size()),
               right.data(),
               static_cast<int>(right.size()),
               TRUE) == CSTR_EQUAL;
}

[[nodiscard]] inline std::uint64_t SaturatingAdd(
    const std::uint64_t left,
    const std::uint64_t right) noexcept {
    if (left > (std::numeric_limits<std::uint64_t>::max)() - right) {
        return (std::numeric_limits<std::uint64_t>::max)();
    }
    return left + right;
}

[[nodiscard]] inline std::wstring LowercaseInvariant(const std::wstring_view text) {
    if (text.empty()) {
        return {};
    }
    const int required = ::LCMapStringEx(
        LOCALE_NAME_INVARIANT,
        LCMAP_LOWERCASE,
        text.data(),
        static_cast<int>(text.size()),
        nullptr,
        0,
        nullptr,
        nullptr,
        0);
    if (required <= 0) {
        return std::wstring(text);
    }
    std::wstring lowered(static_cast<std::size_t>(required), L'\0');
    const int written = ::LCMapStringEx(
        LOCALE_NAME_INVARIANT,
        LCMAP_LOWERCASE,
        text.data(),
        static_cast<int>(text.size()),
        lowered.data(),
        required,
        nullptr,
        nullptr,
        0);
    if (written <= 0) {
        return std::wstring(text);
    }
    lowered.resize(static_cast<std::size_t>(written));
    return lowered;
}

// Converts long local drive paths (X:\...) to \\?\ extended-length form so
// Win32 file APIs handle paths >260 characters even without registry LongPathsEnabled.
[[nodiscard]] inline std::wstring ToExtendedLengthPath(const std::filesystem::path& path) {
    std::wstring native = path.lexically_normal().native();
    if (native.empty() || native.rfind(L"\\\\?\\", 0U) == 0U) {
        return native;
    }
    if (native.size() < 248U) {
        return native;
    }
    const bool is_drive_absolute =
        native.size() >= 3U &&
        ((native[0] >= L'A' && native[0] <= L'Z') || (native[0] >= L'a' && native[0] <= L'z')) &&
        native[1] == L':' &&
        (native[2] == L'\\' || native[2] == L'/');
    if (is_drive_absolute) {
        for (wchar_t& ch : native) {
            if (ch == L'/') {
                ch = L'\\';
            }
        }
        return L"\\\\?\\" + native;
    }
    return native;
}

} // namespace everytwins::detail
