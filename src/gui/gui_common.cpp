#include "gui_common.h"

#include <shobjidl_core.h>

#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <exception>
#include <limits>
#include <string_view>

namespace everytwins::gui {

int ScaleForDpi(const int logical_pixels, const UINT dpi) {
    return MulDiv(logical_pixels, static_cast<int>(dpi), 96);
}

HFONT CreateMessageFontForDpi(const UINT dpi) {
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    if (SystemParametersInfoForDpi(
            SPI_GETNONCLIENTMETRICS,
            sizeof(metrics),
            &metrics,
            0,
            dpi) == FALSE) {
        return nullptr;
    }
    return CreateFontIndirectW(&metrics.lfMessageFont);
}

std::wstring Trim(std::wstring value) {
    const auto is_space = [](const wchar_t character) {
        return std::iswspace(static_cast<wint_t>(character)) != 0;
    };
    const auto first = std::find_if_not(value.begin(), value.end(), is_space);
    const auto last = std::find_if_not(value.rbegin(), value.rend(), is_space).base();
    if (first >= last) {
        return {};
    }
    return {first, last};
}

std::wstring Lowercase(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(), [](const wchar_t character) {
        return static_cast<wchar_t>(std::towlower(static_cast<wint_t>(character)));
    });
    return value;
}

std::optional<std::uint64_t> ParseMinimumSize(std::wstring text) {
    text = Lowercase(Trim(std::move(text)));
    if (text == Text(TextId::GuiUnlimited) || text == L"unlimited" || text == L"0") {
        return 0U;
    }

    std::size_t consumed{};
    std::uint64_t value{};
    try {
        value = std::stoull(text, &consumed, 10);
    } catch (const std::exception&) {
        return std::nullopt;
    }
    while (consumed < text.size() && std::iswspace(static_cast<wint_t>(text[consumed])) != 0) {
        ++consumed;
    }
    const std::wstring unit = text.substr(consumed);
    std::uint64_t multiplier{};
    if (unit.empty() || unit == L"b" || unit == L"bytes") {
        multiplier = 1U;
    } else if (unit == L"kib" || unit == L"kb") {
        multiplier = 1024ULL;
    } else if (unit == L"mib" || unit == L"mb") {
        multiplier = 1024ULL * 1024ULL;
    } else if (unit == L"gib" || unit == L"gb") {
        multiplier = 1024ULL * 1024ULL * 1024ULL;
    } else if (unit == L"tib" || unit == L"tb") {
        multiplier = 1024ULL * 1024ULL * 1024ULL * 1024ULL;
    } else {
        return std::nullopt;
    }
    const std::uint64_t maximum = (std::numeric_limits<std::uint64_t>::max)();
    if (value > maximum / multiplier) {
        return std::nullopt;
    }
    return value * multiplier;
}

std::wstring FormatByteCount(const std::uint64_t bytes) {
    const std::wstring_view units[] = {
        Text(TextId::GuiUnitBytes),
        Text(TextId::GuiUnitKib),
        Text(TextId::GuiUnitMib),
        Text(TextId::GuiUnitGib),
        Text(TextId::GuiUnitTib)};
    long double value = static_cast<long double>(bytes);
    std::size_t unit_index{};
    while (value >= 1024.0L && unit_index + 1U < std::size(units)) {
        value /= 1024.0L;
        ++unit_index;
    }
    wchar_t buffer[96]{};
    if (unit_index == 0U) {
        _snwprintf_s(buffer, _countof(buffer), _TRUNCATE, L"%llu %ls", bytes, units[unit_index].data());
    } else {
        _snwprintf_s(buffer, _countof(buffer), _TRUNCATE, L"%.2Lf %ls", value, units[unit_index].data());
    }
    return buffer;
}

std::uint64_t SaturatingAdd(const std::uint64_t left, const std::uint64_t right) {
    const std::uint64_t maximum = (std::numeric_limits<std::uint64_t>::max)();
    return right > maximum - left ? maximum : left + right;
}

std::uint64_t SaturatingMultiply(const std::uint64_t left, const std::uint64_t right) {
    if (left == 0U || right == 0U) {
        return 0U;
    }
    const std::uint64_t maximum = (std::numeric_limits<std::uint64_t>::max)();
    return left > maximum / right ? maximum : left * right;
}

std::wstring WindowText(const HWND window) {
    const int length = GetWindowTextLengthW(window);
    if (length <= 0) {
        return {};
    }
    std::wstring value(static_cast<std::size_t>(length) + 1U, L'\0');
    GetWindowTextW(window, value.data(), static_cast<int>(value.size()));
    value.resize(static_cast<std::size_t>(length));
    return value;
}

std::wstring FormatFileTimeForPreview(const FILETIME& file_time) {
    if (file_time.dwLowDateTime == 0U && file_time.dwHighDateTime == 0U) {
        return Text(TextId::Unknown);
    }
    SYSTEMTIME utc{};
    SYSTEMTIME local{};
    if (FileTimeToSystemTime(&file_time, &utc) == FALSE ||
        SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local) == FALSE) {
        return Text(TextId::Unknown);
    }
    wchar_t buffer[64]{};
    _snwprintf_s(
        buffer,
        _countof(buffer),
        _TRUNCATE,
        L"%04u-%02u-%02u %02u:%02u:%02u",
        static_cast<unsigned>(local.wYear),
        static_cast<unsigned>(local.wMonth),
        static_cast<unsigned>(local.wDay),
        static_cast<unsigned>(local.wHour),
        static_cast<unsigned>(local.wMinute),
        static_cast<unsigned>(local.wSecond));
    return buffer;
}

std::optional<std::wstring> BrowseForFolderModern(
    const HWND owner,
    const wchar_t* title) {
    IFileOpenDialog* dialog = nullptr;
    const HRESULT hr = ::CoCreateInstance(
        CLSID_FileOpenDialog,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&dialog));
    if (FAILED(hr) || dialog == nullptr) {
        return std::nullopt;
    }

    DWORD options = 0U;
    if (SUCCEEDED(dialog->GetOptions(&options))) {
        dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    }
    if (title != nullptr) {
        dialog->SetTitle(title);
    }

    std::optional<std::wstring> selected;
    if (SUCCEEDED(dialog->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item)) && item != nullptr) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path != nullptr) {
                selected = path;
                ::CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    dialog->Release();
    return selected;
}

bool IsTerminalState(const ScanState state) {
    return state == ScanState::Completed || state == ScanState::Cancelled || state == ScanState::Failed;
}

bool HasContentRevalidation(const DuplicateGroup& group) {
    return (group.verification == DuplicateVerification::FullBlake3 ||
            group.verification == DuplicateVerification::ByteForByte) &&
           group.files.size() >= 2U && group.verified_identities.size() == group.files.size();
}

std::wstring DescribeCleanupResult(const RecycleBinCleanupResult& result) {
    switch (result.status) {
    case RecycleBinCleanupStatus::Recycled:
        return Text(TextId::GuiCleanupStatusMoved);
    case RecycleBinCleanupStatus::ReadyForRecycle:
        return Text(TextId::GuiCleanupStatusReady);
    case RecycleBinCleanupStatus::InvalidRequest:
        return Text(TextId::GuiCleanupStatusInvalidRequest);
    case RecycleBinCleanupStatus::Unavailable:
        return Text(TextId::GuiCleanupStatusUnavailable);
    case RecycleBinCleanupStatus::AccessDenied:
        return Text(TextId::GuiCleanupStatusAccessDenied);
    case RecycleBinCleanupStatus::UnsupportedFile:
        return Text(TextId::GuiCleanupStatusUnsupported);
    case RecycleBinCleanupStatus::ChangedSinceVerification:
        return Text(TextId::GuiCleanupStatusChanged);
    case RecycleBinCleanupStatus::RecycleBinUnavailable:
        return Text(TextId::GuiCleanupStatusRecycleUnavailable);
    case RecycleBinCleanupStatus::ShellFailure:
        return Text(TextId::GuiCleanupStatusShellFailed);
    case RecycleBinCleanupStatus::AuditFailure:
        return Text(TextId::GuiCleanupStatusAuditFailed);
    case RecycleBinCleanupStatus::Cancelled:
        return Text(TextId::GuiCleanupStatusCancelled);
    case RecycleBinCleanupStatus::IoError:
        return Text(TextId::GuiCleanupStatusIoFailed);
    }
    return Text(TextId::GuiCleanupStatusUnknown);
}

} // namespace everytwins::gui
