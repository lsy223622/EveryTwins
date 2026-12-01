#pragma once

#include "everytwins/cleanup_batch.h"
#include "everytwins/localization.h"
#include "everytwins/physical_space.h"
#include "everytwins/scan_session.h"

#include <windows.h>
#include <commctrl.h>
#include <objbase.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace everytwins::gui {

constexpr wchar_t kWindowClassName[] = L"EveryTwins.MainWindow";
constexpr wchar_t kRangeEditorWindowClassName[] = L"EveryTwins.RangeEditor";
constexpr wchar_t kScanDiagnosticsWindowClassName[] = L"EveryTwins.ScanDiagnostics";
constexpr wchar_t kCleanupResultsWindowClassName[] = L"EveryTwins.CleanupResults";
constexpr wchar_t kPreviewPaneWindowClassName[] = L"EveryTwins.PreviewPane";

constexpr UINT kScanEventMessage = WM_APP + 101U;
constexpr UINT kRangeEditorResultMessage = WM_APP + 102U;
constexpr UINT kScanDiagnosticsClosedMessage = WM_APP + 103U;
constexpr UINT kCleanupEventMessage = WM_APP + 104U;
constexpr UINT kCleanupResultsClosedMessage = WM_APP + 105U;
constexpr UINT kPreviewReadyMessage = WM_APP + 106U;

constexpr UINT_PTR kScanEventDrainTimer = 1U;
constexpr UINT_PTR kCleanupEventDrainTimer = 2U;
constexpr std::size_t kMaximumPendingScanEvents = 256U;
constexpr std::size_t kScanEventDrainBatchSize = 32U;
constexpr std::size_t kMaximumPendingCleanupEvents = 256U;
constexpr std::size_t kCleanupEventDrainBatchSize = 32U;
constexpr std::size_t kMaximumCleanupHistoryEntries = 512U;
constexpr std::size_t kMaximumDiagnosticErrors = 256U;

constexpr int kCommandScanStart = 1001;
constexpr int kCommandScanPause = 1002;
constexpr int kCommandScanStop = 1003;
constexpr int kCommandAbout = 1004;
constexpr int kCommandScanDiagnostics = 1005;
constexpr int kCommandCleanupCheckedFiles = 1006;
constexpr int kCommandCleanupHistory = 1007;

constexpr int kControlScope = 2001;
constexpr int kControlScopePath = 2002;
constexpr int kControlBrowse = 2003;
constexpr int kControlMinimumSize = 2004;
constexpr int kControlScanOrder = 2005;
constexpr int kControlResults = 2006;
constexpr int kControlVerificationMode = 2007;
constexpr int kControlMatchFileName = 2008;
constexpr int kControlEditRange = 2009;
constexpr int kControlPreviewPane = 2010;
constexpr int kControlPreviewThumbnail = 2011;
constexpr int kControlPreviewName = 2012;
constexpr int kControlPreviewType = 2013;
constexpr int kControlPreviewSize = 2014;
constexpr int kControlPreviewLocation = 2015;
constexpr int kControlPreviewCreated = 2016;
constexpr int kControlPreviewModified = 2017;

constexpr UINT_PTR kResultHeaderSubclassId = 1U;
constexpr UINT_PTR kStatusBarSubclassId = 2U;
constexpr int kPreviewStatusAreaWidthAt96Dpi = 28;
constexpr UINT kResultContextOpenPath = 0x7FFFU;
constexpr int kResultColumnToggleBase = 2100;

constexpr int kRangeIncludeList = 3001;
constexpr int kRangeExcludeList = 3002;
constexpr int kRangeIncludeBrowse = 3003;
constexpr int kRangeExcludeBrowse = 3004;
constexpr int kRangeIncludeRemove = 3005;
constexpr int kRangeExcludeRemove = 3006;
constexpr int kDiagnosticsErrorList = 3101;
constexpr int kCleanupResultsList = 3301;

enum class ScopeComboIndex : int {
    AllIndexed = 0,
    SingleFolder = 1,
    CustomRange = 2,
};

enum class VerificationComboIndex : int {
    MetadataOnly = 0,
    SampleHash = 1,
    FullBlake3 = 2,
    ByteForByte = 3,
};

enum class ResultColumnIndex : int {
    Select = 0,
    Name = 1,
    Path = 2,
    FileSize = 3,
    Copies = 4,
    LogicalDuplicate = 5,
    Verification = 6,
};

struct ResultColumnSpec final {
    const wchar_t* title;
    int minimum_width_at_96_dpi;
};

struct WindowPlacement final {
    HWND window{};
    int x{};
    int y{};
    int width{};
    int height{};
};

struct RangeEditorResult final {
    std::vector<std::filesystem::path> include_paths{};
    std::vector<std::filesystem::path> exclude_paths{};
};

struct ScanDiagnosticError final {
    std::filesystem::path path{};
    std::wstring message{};
};

using CleanupPlan = CleanupSelectionPlan;
using CleanupWorkItem = CleanupBatchWorkItem;
using CleanupEvent = CleanupBatchEvent;

struct CleanupHistoryEntry final {
    std::filesystem::path path{};
    std::uint64_t logical_size{};
    RecycleBinCleanupResult result{};
    bool physical_estimate_complete{};
    std::uint64_t selected_estimated_reclaim_before_bytes{};
    std::uint64_t selected_estimated_reclaim_after_bytes{};
};

// The range editor is a separately created native window, so the standard
// message loop needs this handle to provide dialog-style Tab and Escape keys.
inline HWND g_active_range_editor{};

class ScopedComSta final {
public:
    ScopedComSta() noexcept {
        hr_ = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (hr_ == S_OK || hr_ == S_FALSE) {
            initialized_ = true;
        }
    }

    ~ScopedComSta() {
        if (initialized_) {
            ::CoUninitialize();
        }
    }

    ScopedComSta(const ScopedComSta&) = delete;
    ScopedComSta& operator=(const ScopedComSta&) = delete;

    [[nodiscard]] bool Succeeded() const noexcept {
        return SUCCEEDED(hr_) || hr_ == RPC_E_CHANGED_MODE;
    }

private:
    HRESULT hr_{E_FAIL};
    bool initialized_{false};
};

[[nodiscard]] int ScaleForDpi(int logical_pixels, UINT dpi);
[[nodiscard]] HFONT CreateMessageFontForDpi(UINT dpi);
[[nodiscard]] std::wstring Trim(std::wstring value);
[[nodiscard]] std::wstring Lowercase(std::wstring value);
[[nodiscard]] std::optional<std::uint64_t> ParseMinimumSize(std::wstring text);
[[nodiscard]] std::wstring FormatByteCount(std::uint64_t bytes);
[[nodiscard]] std::uint64_t SaturatingAdd(std::uint64_t left, std::uint64_t right);
[[nodiscard]] std::uint64_t SaturatingMultiply(std::uint64_t left, std::uint64_t right);
[[nodiscard]] std::wstring WindowText(HWND window);
[[nodiscard]] std::wstring FormatFileTimeForPreview(const FILETIME& file_time);
[[nodiscard]] std::optional<std::wstring> BrowseForFolderModern(HWND owner, const wchar_t* title);
[[nodiscard]] bool IsTerminalState(ScanState state);
[[nodiscard]] bool HasContentRevalidation(const DuplicateGroup& group);
[[nodiscard]] std::wstring DescribeCleanupResult(const RecycleBinCleanupResult& result);

template <std::size_t Count>
void ApplyWindowPlacements(const std::array<WindowPlacement, Count>& placements) {
    HDWP batch = BeginDeferWindowPos(static_cast<int>(Count));
    if (batch != nullptr) {
        for (const WindowPlacement& placement : placements) {
            if (placement.window == nullptr) {
                continue;
            }
            batch = DeferWindowPos(
                batch,
                placement.window,
                nullptr,
                placement.x,
                placement.y,
                placement.width,
                placement.height,
                SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOZORDER);
            if (batch == nullptr) {
                break;
            }
        }
        if (batch != nullptr && EndDeferWindowPos(batch) != FALSE) {
            return;
        }
    }

    for (const WindowPlacement& placement : placements) {
        if (placement.window != nullptr) {
            SetWindowPos(
                placement.window,
                nullptr,
                placement.x,
                placement.y,
                placement.width,
                placement.height,
                SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOZORDER);
        }
    }
}

} // namespace everytwins::gui
