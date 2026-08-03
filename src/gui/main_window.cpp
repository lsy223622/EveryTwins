#include "main_window.h"

#include "everytwins/recycle_bin_cleanup.h"
#include "everytwins/physical_space.h"
#include "everytwins/scan_session.h"
#include "everytwins/localization.h"

#include <commctrl.h>
#include <shellapi.h>
#include <shlobj_core.h>
#include <shobjidl_core.h>
#include <uxtheme.h>
#include <vssym32.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cwctype>
#include <deque>
#include <exception>
#include <filesystem>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace everytwins::gui {
namespace {

constexpr wchar_t kWindowClassName[] = L"EveryTwins.MainWindow";
constexpr wchar_t kRangeEditorWindowClassName[] = L"EveryTwins.RangeEditor";
constexpr wchar_t kScanDiagnosticsWindowClassName[] = L"EveryTwins.ScanDiagnostics";
constexpr wchar_t kCleanupSelectionWindowClassName[] = L"EveryTwins.CleanupSelection";
constexpr wchar_t kCleanupResultsWindowClassName[] = L"EveryTwins.CleanupResults";
constexpr wchar_t kPreviewPaneWindowClassName[] = L"EveryTwins.PreviewPane";
constexpr UINT kScanEventMessage = WM_APP + 101U;
constexpr UINT kRangeEditorResultMessage = WM_APP + 102U;
constexpr UINT kScanDiagnosticsClosedMessage = WM_APP + 103U;
constexpr UINT kCleanupSelectionClosedMessage = WM_APP + 104U;
constexpr UINT kCleanupPlanMessage = WM_APP + 105U;
constexpr UINT kCleanupEventMessage = WM_APP + 106U;
constexpr UINT kCleanupResultsClosedMessage = WM_APP + 107U;
constexpr UINT kPreviewReadyMessage = WM_APP + 108U;
constexpr UINT_PTR kScanEventDrainTimer = 1U;
constexpr UINT_PTR kCleanupEventDrainTimer = 2U;
constexpr std::size_t kMaximumPendingScanEvents = 256U;
constexpr std::size_t kScanEventDrainBatchSize = 32U;
constexpr std::size_t kMaximumPendingCleanupEvents = 256U;
constexpr std::size_t kCleanupEventDrainBatchSize = 32U;
constexpr std::size_t kMaximumCleanupHistoryEntries = 512U;
constexpr std::size_t kMaximumDiagnosticErrors = 256U;

// The range editor is a separately created native window, so the standard
// message loop needs this handle to provide dialog-style Tab and Escape keys.
HWND g_active_range_editor{};
HWND g_active_cleanup_selection{};

LRESULT CALLBACK PreviewPaneWindowProcedure(
    const HWND window,
    const UINT message,
    const WPARAM w_param,
    const LPARAM l_param) {
    switch (message) {
    case WM_ERASEBKGND: {
        RECT client{};
        GetClientRect(window, &client);
        FillRect(reinterpret_cast<HDC>(w_param), &client, GetSysColorBrush(COLOR_WINDOW));
        return 1;
    }
    case WM_CTLCOLORSTATIC:
        SetBkMode(reinterpret_cast<HDC>(w_param), TRANSPARENT);
        SetTextColor(reinterpret_cast<HDC>(w_param), GetSysColor(COLOR_WINDOWTEXT));
        SetBkColor(reinterpret_cast<HDC>(w_param), GetSysColor(COLOR_WINDOW));
        return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    default:
        break;
    }
    return DefWindowProcW(window, message, w_param, l_param);
}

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
// The header owns the single rendered master checkbox.  Keep the subclass
// identifier separate from child-control IDs so no second native checkbox
// can be accidentally created over the header cell.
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
constexpr int kCleanupSelectionList = 3201;
constexpr int kCleanupResultsList = 3301;

struct ResultColumnSpec final {
    const wchar_t* title;
    int minimum_width_at_96_dpi;
};

const ResultColumnSpec kResultColumns[] = {
    {L"", 28},
    {Text(TextId::GuiColumnName), 220},
    {Text(TextId::GuiColumnPath), 360},
    {Text(TextId::GuiColumnFileSize), 130},
    {Text(TextId::GuiColumnCopies), 70},
    {Text(TextId::GuiColumnLogicalDuplicate), 150},
    {Text(TextId::GuiColumnVerification), 175},
};

[[nodiscard]] bool IsTerminalState(const ScanState state) {
    return state == ScanState::Completed || state == ScanState::Cancelled || state == ScanState::Failed;
}

[[nodiscard]] int ScaleForDpi(const int logical_pixels, const UINT dpi) {
    return MulDiv(logical_pixels, static_cast<int>(dpi), 96);
}

[[nodiscard]] std::wstring Trim(std::wstring value) {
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

[[nodiscard]] std::wstring Lowercase(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(), [](const wchar_t character) {
        return static_cast<wchar_t>(std::towlower(static_cast<wint_t>(character)));
    });
    return value;
}

[[nodiscard]] std::optional<std::uint64_t> ParseMinimumSize(std::wstring text) {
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

[[nodiscard]] std::wstring FormatByteCount(const std::uint64_t bytes) {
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

[[nodiscard]] std::uint64_t SaturatingAdd(
    const std::uint64_t left,
    const std::uint64_t right) {
    const std::uint64_t maximum = (std::numeric_limits<std::uint64_t>::max)();
    return right > maximum - left ? maximum : left + right;
}

[[nodiscard]] std::wstring WindowText(const HWND window) {
    const int length = GetWindowTextLengthW(window);
    if (length <= 0) {
        return {};
    }
    std::wstring value(static_cast<std::size_t>(length) + 1U, L'\0');
    GetWindowTextW(window, value.data(), static_cast<int>(value.size()));
    value.resize(static_cast<std::size_t>(length));
    return value;
}

struct RangeEditorResult final {
    std::vector<std::filesystem::path> include_paths{};
    std::vector<std::filesystem::path> exclude_paths{};
};

struct ScanDiagnosticError final {
    std::filesystem::path path{};
    std::wstring message{};
};

struct CleanupPlan final {
    std::shared_ptr<const DuplicateGroup> group{};
    std::size_t retained_index{};
    std::vector<std::size_t> target_indices{};
};

struct CleanupWorkItem final {
    std::uint64_t group_id{};
    std::filesystem::path path{};
    std::uint64_t logical_size{};
    std::chrono::system_clock::time_point verified_at{};
    std::shared_ptr<const DuplicateGroup> group{};
    std::size_t target_index{};
    RecycleBinCleanupItem item{};
};

struct CleanupEvent final {
    std::uint64_t group_id{};
    std::filesystem::path path{};
    std::uint64_t logical_size{};
    RecycleBinCleanupResult result{};
    bool completed{};
    std::size_t completed_count{};
    std::size_t total_count{};
    bool physical_estimate_complete{};
    std::uint64_t selected_estimated_reclaim_before_bytes{};
    std::uint64_t selected_estimated_reclaim_after_bytes{};
};

struct CleanupHistoryEntry final {
    std::filesystem::path path{};
    std::uint64_t logical_size{};
    RecycleBinCleanupResult result{};
    bool physical_estimate_complete{};
    std::uint64_t selected_estimated_reclaim_before_bytes{};
    std::uint64_t selected_estimated_reclaim_after_bytes{};
};

enum class ResultRowKind {
    Group,
    File,
};

enum class ResultCheckState {
    Unchecked,
    Mixed,
    Checked,
};

struct ResultDisplayRow final {
    ResultRowKind kind{ResultRowKind::Group};
    std::size_t group_index{};
    std::size_t file_index{};
};

struct ResultSelectionKey final {
    std::uint64_t group_id{};
    ResultRowKind kind{ResultRowKind::Group};
    std::filesystem::path path{};

    friend bool operator==(const ResultSelectionKey& left, const ResultSelectionKey& right) {
        return left.group_id == right.group_id && left.kind == right.kind && left.path == right.path;
    }
};

struct PreviewData final {
    std::uint64_t generation{};
    std::wstring name{};
    std::wstring type{};
    std::wstring size{};
    std::wstring location{};
    std::wstring created{};
    std::wstring modified{};
    HBITMAP bitmap{};
};

struct PreviewSelectionKey final {
    std::uint64_t group_id{};
    std::filesystem::path path{};

    friend bool operator==(const PreviewSelectionKey& left, const PreviewSelectionKey& right) {
        return left.group_id == right.group_id && left.path == right.path;
    }
};

struct SelectedFileSummary final {
    std::uint64_t bytes{};
    std::size_t count{};
};

struct ResultTotals final {
    std::uint64_t bytes{};
    std::size_t groups{};
    std::size_t files{};
};

[[nodiscard]] std::uint64_t SaturatingMultiply(
    const std::uint64_t left,
    const std::uint64_t right) {
    const std::uint64_t maximum = (std::numeric_limits<std::uint64_t>::max)();
    return left != 0U && right > maximum / left ? maximum : left * right;
}

[[nodiscard]] std::wstring FormatFileTimeForPreview(const FILETIME& file_time) {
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

class RangeEditorDialog final {
public:
    RangeEditorDialog(
        const HWND owner,
        const std::vector<std::filesystem::path>& include_paths,
        const std::vector<std::filesystem::path>& exclude_paths)
        : owner_(owner),
          include_paths_(include_paths),
          exclude_paths_(exclude_paths) {
    }

    ~RangeEditorDialog() {
        if (ui_font_ != nullptr) {
            DeleteObject(ui_font_);
        }
    }

    [[nodiscard]] HWND window() const noexcept {
        return window_;
    }

    [[nodiscard]] bool Create() {
        WNDCLASSEXW window_class{};
        window_class.cbSize = sizeof(window_class);
        window_class.style = CS_HREDRAW | CS_VREDRAW;
        window_class.lpfnWndProc = WindowProcedure;
        window_class.hInstance = GetModuleHandleW(nullptr);
        window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        window_class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        window_class.lpszClassName = kRangeEditorWindowClassName;
        if (RegisterClassExW(&window_class) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return false;
        }

        const UINT dpi = GetDpiForWindow(owner_);
        UpdateUiFont(dpi);
        window_ = CreateWindowExW(
            WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT,
            kRangeEditorWindowClassName,
            Text(TextId::GuiRangeEditorTitle),
            WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN,
            CW_USEDEFAULT,
            CW_USEDEFAULT,
            ScaleForDpi(620, dpi),
            ScaleForDpi(500, dpi),
            owner_,
            nullptr,
            GetModuleHandleW(nullptr),
            this);
        if (window_ == nullptr) {
            return false;
        }
        g_active_range_editor = window_;
        EnableWindow(owner_, FALSE);
        ShowWindow(window_, SW_SHOW);
        UpdateWindow(window_);
        return true;
    }

private:
    static LRESULT CALLBACK WindowProcedure(
        const HWND window,
        const UINT message,
        const WPARAM w_param,
        const LPARAM l_param) {
        RangeEditorDialog* self = reinterpret_cast<RangeEditorDialog*>(
            GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(l_param);
            self = static_cast<RangeEditorDialog*>(create->lpCreateParams);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->window_ = window;
        }
        return self != nullptr ? self->HandleMessage(message, w_param, l_param)
                               : DefWindowProcW(window, message, w_param, l_param);
    }

    LRESULT HandleMessage(const UINT message, const WPARAM w_param, const LPARAM l_param) {
        switch (message) {
        case WM_CREATE:
            return CreateControls() ? 0 : -1;
        case WM_SIZE:
            LayoutControls();
            return 0;
        case WM_GETMINMAXINFO: {
            auto* min_max = reinterpret_cast<MINMAXINFO*>(l_param);
            const UINT dpi = GetDpiForWindow(window_);
            min_max->ptMinTrackSize.x = ScaleForDpi(460, dpi);
            min_max->ptMinTrackSize.y = ScaleForDpi(390, dpi);
            return 0;
        }
        case WM_DPICHANGED: {
            UpdateUiFont(HIWORD(w_param));
            const auto* suggested = reinterpret_cast<const RECT*>(l_param);
            SetWindowPos(
                window_,
                nullptr,
                suggested->left,
                suggested->top,
                suggested->right - suggested->left,
                suggested->bottom - suggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
            LayoutControls();
            return 0;
        }
        case WM_SETTINGCHANGE:
        case WM_FONTCHANGE:
            UpdateUiFont(GetDpiForWindow(window_));
            LayoutControls();
            return 0;
        case WM_COMMAND:
            HandleCommand(LOWORD(w_param));
            return 0;
        case WM_NOTIFY:
            return HandleNotify(reinterpret_cast<NMHDR*>(l_param));
        case WM_CTLCOLORSTATIC:
            SetBkMode(reinterpret_cast<HDC>(w_param), TRANSPARENT);
            SetTextColor(reinterpret_cast<HDC>(w_param), GetSysColor(COLOR_WINDOWTEXT));
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        case WM_CTLCOLORBTN:
            // The themed Windows 11 button leaves its rounded corners to the
            // parent brush. Avoid the classic gray rectangle showing below it.
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        case WM_CLOSE:
            DestroyWindow(window_);
            return 0;
        case WM_NCDESTROY:
            CompleteAndDestroy();
            return 0;
        default:
            break;
        }
        return DefWindowProcW(window_, message, w_param, l_param);
    }

    [[nodiscard]] bool CreateControls() {
        const auto create = [&](const wchar_t* class_name, const wchar_t* text, const DWORD style, const int id, const DWORD extended_style = 0) {
            const HWND control = CreateWindowExW(
                extended_style,
                class_name,
                text,
                WS_CHILD | WS_VISIBLE | style,
                0,
                0,
                0,
                0,
                window_,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                nullptr,
                nullptr);
            if (control != nullptr && ui_font_ != nullptr) {
                SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
            }
            return control;
        };

        include_label_ = create(L"STATIC", Text(TextId::GuiIncludeDirectory), SS_LEFT | SS_CENTERIMAGE, 0);
        include_list_ = create(
            WC_LISTVIEWW,
            L"",
            LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_EDITLABELS | LVS_NOCOLUMNHEADER | WS_TABSTOP,
            kRangeIncludeList,
            WS_EX_CLIENTEDGE);
        include_browse_ = create(L"BUTTON", Text(TextId::GuiAdd), BS_PUSHBUTTON | WS_TABSTOP, kRangeIncludeBrowse);
        include_remove_ = create(L"BUTTON", Text(TextId::GuiRemove), BS_PUSHBUTTON | WS_TABSTOP, kRangeIncludeRemove);
        exclude_label_ = create(L"STATIC", Text(TextId::GuiExcludeDirectory), SS_LEFT | SS_CENTERIMAGE, 0);
        exclude_list_ = create(
            WC_LISTVIEWW,
            L"",
            LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_EDITLABELS | LVS_NOCOLUMNHEADER | WS_TABSTOP,
            kRangeExcludeList,
            WS_EX_CLIENTEDGE);
        exclude_browse_ = create(L"BUTTON", Text(TextId::GuiAdd), BS_PUSHBUTTON | WS_TABSTOP, kRangeExcludeBrowse);
        exclude_remove_ = create(L"BUTTON", Text(TextId::GuiRemove), BS_PUSHBUTTON | WS_TABSTOP, kRangeExcludeRemove);
        accept_button_ = create(L"BUTTON", Text(TextId::GuiOk), BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK);
        cancel_button_ = create(L"BUTTON", Text(TextId::GuiCancel), BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL);
        if (include_label_ == nullptr || include_list_ == nullptr || include_browse_ == nullptr ||
            include_remove_ == nullptr || exclude_label_ == nullptr || exclude_list_ == nullptr ||
            exclude_browse_ == nullptr || exclude_remove_ == nullptr ||
            accept_button_ == nullptr || cancel_button_ == nullptr) {
            return false;
        }
        ConfigurePathList(include_list_);
        ConfigurePathList(exclude_list_);
        SetPathListItems(include_list_, include_paths_);
        SetPathListItems(exclude_list_, exclude_paths_);
        LayoutControls();
        return true;
    }

    void HandleCommand(const int command) {
        switch (command) {
        case kRangeIncludeBrowse:
            AppendSelectedFolder(include_list_, Text(TextId::GuiIncludeFolderDialogTitle));
            return;
        case kRangeExcludeBrowse:
            AppendSelectedFolder(exclude_list_, Text(TextId::GuiExcludeFolderDialogTitle));
            return;
        case kRangeIncludeRemove:
            RemoveSelectedPath(include_list_);
            return;
        case kRangeExcludeRemove:
            RemoveSelectedPath(exclude_list_);
            return;
        case IDOK:
            pending_result_ = std::make_unique<RangeEditorResult>();
            pending_result_->include_paths = PathListItems(include_list_);
            pending_result_->exclude_paths = PathListItems(exclude_list_);
            DestroyWindow(window_);
            return;
        case IDCANCEL:
            DestroyWindow(window_);
            return;
        default:
            return;
        }
    }

    void UpdateUiFont(const UINT dpi) {
        NONCLIENTMETRICSW metrics{};
        metrics.cbSize = sizeof(metrics);
        if (SystemParametersInfoForDpi(
                SPI_GETNONCLIENTMETRICS,
                sizeof(metrics),
                &metrics,
                0,
                dpi) == FALSE) {
            return;
        }
        HFONT replacement = CreateFontIndirectW(&metrics.lfMessageFont);
        if (replacement == nullptr) {
            return;
        }
        const HFONT previous = ui_font_;
        ui_font_ = replacement;
        for (const HWND control : {
                 include_label_, include_list_, include_browse_, include_remove_, exclude_label_, exclude_list_,
                 exclude_browse_, exclude_remove_, accept_button_, cancel_button_}) {
            if (control != nullptr) {
                SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
            }
        }
        if (previous != nullptr) {
            DeleteObject(previous);
        }
    }

    void LayoutControls() const {
        RECT client{};
        GetClientRect(window_, &client);
        const UINT dpi = GetDpiForWindow(window_);
        const int margin = ScaleForDpi(10, dpi);
        const int gap = ScaleForDpi(6, dpi);
        const int row_height = (std::max)(ScaleForDpi(24, dpi), GetSystemMetricsForDpi(SM_CYVSCROLL, dpi));
        const int browse_button_width = ScaleForDpi(86, dpi);
        const int remove_button_width = ScaleForDpi(72, dpi);
        const int client_width = client.right - client.left;
        const int client_height = client.bottom - client.top;
        const int button_y = client_height - margin - row_height;
        const int label_to_list = row_height + gap;
        const int list_height = (std::max)(
            ScaleForDpi(90, dpi),
            (button_y - margin - label_to_list * 2 - gap * 2) / 2);
        const int include_list_y = margin + label_to_list;
        const int exclude_label_y = include_list_y + list_height + gap;
        const int exclude_list_y = exclude_label_y + label_to_list;
        const int exclude_list_height = (std::max)(ScaleForDpi(90, dpi), button_y - gap - exclude_list_y);
        const int right = client_width - margin;
        const int content_width = client_width - margin * 2;
        const int label_width = content_width - browse_button_width - remove_button_width - gap * 2;

        MoveWindow(include_label_, margin, margin, label_width, row_height, TRUE);
        MoveWindow(include_browse_, margin + label_width + gap, margin, browse_button_width, row_height, TRUE);
        MoveWindow(include_remove_, right - remove_button_width, margin, remove_button_width, row_height, TRUE);
        MoveWindow(include_list_, margin, include_list_y, content_width, list_height, TRUE);
        MoveWindow(exclude_label_, margin, exclude_label_y, label_width, row_height, TRUE);
        MoveWindow(exclude_browse_, margin + label_width + gap, exclude_label_y, browse_button_width, row_height, TRUE);
        MoveWindow(exclude_remove_, right - remove_button_width, exclude_label_y, remove_button_width, row_height, TRUE);
        MoveWindow(exclude_list_, margin, exclude_list_y, content_width, exclude_list_height, TRUE);
        UpdatePathListColumnWidth(include_list_);
        UpdatePathListColumnWidth(exclude_list_);
        MoveWindow(cancel_button_, right - browse_button_width, button_y, browse_button_width, row_height, TRUE);
        MoveWindow(accept_button_, right - browse_button_width * 2 - gap, button_y, browse_button_width, row_height, TRUE);
    }

    LRESULT HandleNotify(const NMHDR* notification) {
        if (notification == nullptr) {
            return 0;
        }
        const HWND list = notification->idFrom == kRangeIncludeList ? include_list_
                         : notification->idFrom == kRangeExcludeList ? exclude_list_
                                                                        : nullptr;
        if (list == nullptr) {
            return 0;
        }
        if (notification->code == NM_CLICK) {
            const auto* activation = reinterpret_cast<const NMITEMACTIVATE*>(notification);
            if (activation->iItem >= 0 && ListView_GetEditControl(list) == nullptr) {
                ListView_EditLabel(list, activation->iItem);
            }
            return 0;
        }
        if (notification->code == LVN_ENDLABELEDITW) {
            const auto* edit = reinterpret_cast<const NMLVDISPINFOW*>(notification);
            return edit->item.pszText != nullptr && !Trim(edit->item.pszText).empty() ? TRUE : FALSE;
        }
        return 0;
    }

    static void ConfigurePathList(const HWND list) {
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
        SetWindowTheme(list, L"Explorer", nullptr);
        LVCOLUMNW column{};
        column.mask = LVCF_WIDTH;
        column.cx = 1;
        ListView_InsertColumn(list, 0, &column);
    }

    static void SetPathListItems(const HWND list, const std::vector<std::filesystem::path>& paths) {
        ListView_DeleteAllItems(list);
        for (const std::filesystem::path& path : paths) {
            LVITEMW item{};
            item.mask = LVIF_TEXT;
            item.iItem = ListView_GetItemCount(list);
            item.pszText = const_cast<wchar_t*>(path.c_str());
            ListView_InsertItem(list, &item);
        }
    }

    [[nodiscard]] static std::wstring PathListItemText(const HWND list, const int index) {
        std::array<wchar_t, 32768U> text{};
        ListView_GetItemText(list, index, 0, text.data(), static_cast<int>(text.size()));
        return Trim(text.data());
    }

    [[nodiscard]] static std::vector<std::filesystem::path> PathListItems(const HWND list) {
        std::vector<std::filesystem::path> paths;
        const int count = ListView_GetItemCount(list);
        for (int index = 0; index < count; ++index) {
            const std::wstring path = PathListItemText(list, index);
            if (!path.empty()) {
                paths.emplace_back(path);
            }
        }
        return paths;
    }

    static void UpdatePathListColumnWidth(const HWND list) {
        RECT client{};
        GetClientRect(list, &client);
        ListView_SetColumnWidth(list, 0, (std::max)(1, static_cast<int>(client.right - client.left)));
    }

    static void RemoveSelectedPath(const HWND list) {
        const int selected = ListView_GetNextItem(list, -1, LVNI_SELECTED);
        if (selected >= 0) {
            ListView_DeleteItem(list, selected);
        }
    }

    void AppendSelectedFolder(const HWND target_list, const wchar_t* title) const {
        BROWSEINFOW options{};
        options.hwndOwner = window_;
        options.lpszTitle = title;
        options.ulFlags = BIF_RETURNONLYFSDIRS;
        LPITEMIDLIST item_id_list = SHBrowseForFolderW(&options);
        if (item_id_list == nullptr) {
            return;
        }
        wchar_t path[MAX_PATH]{};
        if (SHGetPathFromIDListW(item_id_list, path) != FALSE) {
            LVITEMW item{};
            item.mask = LVIF_TEXT;
            item.iItem = ListView_GetItemCount(target_list);
            item.pszText = path;
            const int inserted = ListView_InsertItem(target_list, &item);
            if (inserted >= 0) {
                ListView_SetItemState(target_list, inserted, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                ListView_EnsureVisible(target_list, inserted, FALSE);
            }
        }
        CoTaskMemFree(item_id_list);
    }

    void CompleteAndDestroy() {
        if (g_active_range_editor == window_) {
            g_active_range_editor = nullptr;
        }
        if (ui_font_ != nullptr) {
            DeleteObject(ui_font_);
            ui_font_ = nullptr;
        }
        if (owner_ != nullptr && IsWindow(owner_) != FALSE) {
            EnableWindow(owner_, TRUE);
            SetForegroundWindow(owner_);
            RangeEditorResult* result = pending_result_.release();
            if (PostMessageW(owner_, kRangeEditorResultMessage, 0, reinterpret_cast<LPARAM>(result)) == FALSE) {
                delete result;
            }
        }
        window_ = nullptr;
        delete this;
    }

    HWND owner_{};
    HWND window_{};
    HWND include_label_{};
    HWND include_list_{};
    HWND include_browse_{};
    HWND include_remove_{};
    HWND exclude_label_{};
    HWND exclude_list_{};
    HWND exclude_browse_{};
    HWND exclude_remove_{};
    HWND accept_button_{};
    HWND cancel_button_{};
    HFONT ui_font_{};
    std::vector<std::filesystem::path> include_paths_{};
    std::vector<std::filesystem::path> exclude_paths_{};
    std::unique_ptr<RangeEditorResult> pending_result_{};
};

class ScanDiagnosticsWindow final {
public:
    ScanDiagnosticsWindow(
        const HWND owner,
        ScanStatistics statistics,
        std::vector<ScanDiagnosticError> errors)
        : owner_(owner),
          statistics_(std::move(statistics)),
          errors_(std::move(errors)) {
    }

    ~ScanDiagnosticsWindow() {
        if (ui_font_ != nullptr) {
            DeleteObject(ui_font_);
        }
    }

    [[nodiscard]] HWND window() const noexcept {
        return window_;
    }

    // MainWindow invokes these only while handling a drained ScanSession event
    // on the UI thread. The worker never reaches this modeless window directly.
    void UpdateStatistics(const ScanStatistics& statistics) {
        statistics_ = statistics;
        RefreshSummaryRows();
    }

    void AppendError(const ScanDiagnosticError& error) {
        if (errors_.size() == kMaximumDiagnosticErrors) {
            errors_.erase(errors_.begin());
            if (errors_list_ != nullptr && !showing_empty_error_message_) {
                SendMessageW(errors_list_, LB_DELETESTRING, 0, 0);
            }
        }
        errors_.push_back(error);
        if (errors_list_ == nullptr) {
            return;
        }
        if (showing_empty_error_message_) {
            SendMessageW(errors_list_, LB_RESETCONTENT, 0, 0);
            showing_empty_error_message_ = false;
        }
        const std::wstring text = FormatError(errors_.back());
        SendMessageW(errors_list_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
    }

    void ResetErrors() {
        errors_.clear();
        PopulateErrors();
    }

    [[nodiscard]] bool Create() {
        WNDCLASSEXW window_class{};
        window_class.cbSize = sizeof(window_class);
        window_class.style = CS_HREDRAW | CS_VREDRAW;
        window_class.lpfnWndProc = WindowProcedure;
        window_class.hInstance = GetModuleHandleW(nullptr);
        window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        window_class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        window_class.lpszClassName = kScanDiagnosticsWindowClassName;
        if (RegisterClassExW(&window_class) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return false;
        }

        const UINT dpi = GetDpiForWindow(owner_);
        UpdateUiFont(dpi);
        window_ = CreateWindowExW(
            WS_EX_DLGMODALFRAME,
            kScanDiagnosticsWindowClassName,
            Text(TextId::GuiDiagnosticsTitle),
            WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN,
            CW_USEDEFAULT,
            CW_USEDEFAULT,
            ScaleForDpi(820, dpi),
            ScaleForDpi(560, dpi),
            owner_,
            nullptr,
            GetModuleHandleW(nullptr),
            this);
        if (window_ == nullptr) {
            return false;
        }
        ShowWindow(window_, SW_SHOW);
        UpdateWindow(window_);
        return true;
    }

private:
    static LRESULT CALLBACK WindowProcedure(
        const HWND window,
        const UINT message,
        const WPARAM w_param,
        const LPARAM l_param) {
        ScanDiagnosticsWindow* self = reinterpret_cast<ScanDiagnosticsWindow*>(
            GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(l_param);
            self = static_cast<ScanDiagnosticsWindow*>(create->lpCreateParams);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->window_ = window;
        }
        return self != nullptr ? self->HandleMessage(message, w_param, l_param)
                               : DefWindowProcW(window, message, w_param, l_param);
    }

    LRESULT HandleMessage(const UINT message, const WPARAM w_param, const LPARAM l_param) {
        switch (message) {
        case WM_CREATE:
            return CreateControls() ? 0 : -1;
        case WM_SIZE:
            LayoutControls();
            return 0;
        case WM_GETMINMAXINFO: {
            auto* min_max = reinterpret_cast<MINMAXINFO*>(l_param);
            const UINT dpi = GetDpiForWindow(window_);
            min_max->ptMinTrackSize.x = ScaleForDpi(620, dpi);
            min_max->ptMinTrackSize.y = ScaleForDpi(420, dpi);
            return 0;
        }
        case WM_DPICHANGED: {
            UpdateUiFont(HIWORD(w_param));
            const auto* suggested = reinterpret_cast<const RECT*>(l_param);
            SetWindowPos(
                window_,
                nullptr,
                suggested->left,
                suggested->top,
                suggested->right - suggested->left,
                suggested->bottom - suggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
            LayoutControls();
            return 0;
        }
        case WM_SETTINGCHANGE:
        case WM_FONTCHANGE:
            UpdateUiFont(GetDpiForWindow(window_));
            LayoutControls();
            return 0;
        case WM_COMMAND:
            if (LOWORD(w_param) == IDOK || LOWORD(w_param) == IDCANCEL) {
                DestroyWindow(window_);
            }
            return 0;
        case WM_CTLCOLORSTATIC:
            SetBkMode(reinterpret_cast<HDC>(w_param), TRANSPARENT);
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        case WM_CTLCOLORBTN:
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        case WM_CLOSE:
            DestroyWindow(window_);
            return 0;
        case WM_NCDESTROY:
            CompleteAndDestroy();
            return 0;
        default:
            break;
        }
        return DefWindowProcW(window_, message, w_param, l_param);
    }

    [[nodiscard]] bool CreateControls() {
        const auto create = [&](const wchar_t* class_name, const wchar_t* text, const DWORD style, const int id, const DWORD extended_style = 0) {
            const HWND control = CreateWindowExW(
                extended_style,
                class_name,
                text,
                WS_CHILD | WS_VISIBLE | style,
                0,
                0,
                0,
                0,
                window_,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                nullptr,
                nullptr);
            if (control != nullptr && ui_font_ != nullptr) {
                SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
            }
            return control;
        };

        summary_label_ = create(L"STATIC", Text(TextId::GuiDiagnosticsSummaryLabel), SS_LEFT | SS_CENTERIMAGE, 0);
        for (std::size_t index = 0U; index < summary_rows_.size(); ++index) {
            summary_rows_[index] = create(
                L"STATIC",
                L"",
                SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX,
                0);
        }
        error_label_ = create(
            L"STATIC",
            FormatText(TextId::GuiDiagnosticsErrorLabelTemplate, {std::to_wstring(kMaximumDiagnosticErrors)}).c_str(),
            SS_LEFT | SS_CENTERIMAGE,
            0);
        errors_list_ = create(
            L"LISTBOX",
            L"",
            LBS_NOINTEGRALHEIGHT | LBS_DISABLENOSCROLL | WS_VSCROLL | WS_TABSTOP,
            kDiagnosticsErrorList,
            WS_EX_CLIENTEDGE);
        close_button_ = create(L"BUTTON", Text(TextId::GuiClose), BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK);
        if (summary_label_ == nullptr || error_label_ == nullptr || errors_list_ == nullptr ||
            close_button_ == nullptr ||
            std::any_of(summary_rows_.begin(), summary_rows_.end(), [](const HWND control) { return control == nullptr; })) {
            return false;
        }
        SetWindowTheme(errors_list_, L"Explorer", nullptr);
        RefreshSummaryRows();
        PopulateErrors();
        LayoutControls();
        return true;
    }

    [[nodiscard]] static std::wstring FormatError(const ScanDiagnosticError& error) {
        return error.path.empty()
            ? FormatText(TextId::GuiSessionErrorTemplate, {error.message})
            : FormatText(TextId::GuiPathErrorTemplate, {error.path.native(), error.message});
    }

    void RefreshSummaryRows() const {
        if (summary_rows_[0] == nullptr) {
            return;
        }
        const auto rows = SummaryRows();
        for (std::size_t index = 0U; index < rows.size(); ++index) {
            SetWindowTextW(summary_rows_[index], rows[index].c_str());
        }
    }

    void PopulateErrors() {
        if (errors_list_ == nullptr) {
            return;
        }
        SendMessageW(errors_list_, LB_RESETCONTENT, 0, 0);
        if (errors_.empty()) {
            SendMessageW(
                errors_list_,
                LB_ADDSTRING,
                0,
                reinterpret_cast<LPARAM>(Text(TextId::GuiNoSingleFileErrors)));
            showing_empty_error_message_ = true;
            return;
        }
        for (const ScanDiagnosticError& error : errors_) {
            const std::wstring text = FormatError(error);
            SendMessageW(errors_list_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
        }
        showing_empty_error_message_ = false;
    }

    [[nodiscard]] std::array<std::wstring, 7U> SummaryRows() const {
        const QueryStatistics& query = statistics_.query;
        std::uint64_t skipped = SaturatingAdd(query.skipped_outside_scope_count, query.skipped_root_result_count);
        skipped = SaturatingAdd(skipped, query.skipped_reparse_point_count);
        skipped = SaturatingAdd(skipped, query.skipped_unsupported_volume_count);
        skipped = SaturatingAdd(skipped, query.skipped_invalid_result_count);
        return {{
            FormatText(
                TextId::GuiDiagnosticsCandidatesTemplate,
                {std::to_wstring(query.native_result_count),
                 std::to_wstring(query.emitted_candidate_count),
                 std::to_wstring(skipped)}),
            FormatText(
                TextId::GuiDiagnosticsSkippedTemplate,
                {std::to_wstring(query.skipped_outside_scope_count),
                 std::to_wstring(query.skipped_root_result_count),
                 std::to_wstring(query.skipped_reparse_point_count),
                 std::to_wstring(query.skipped_unsupported_volume_count),
                 std::to_wstring(query.skipped_invalid_result_count)}),
            FormatText(
                TextId::GuiDiagnosticsGroupsTemplate,
                {std::to_wstring(statistics_.candidate_groups_started),
                 std::to_wstring(statistics_.candidate_groups_completed)}),
            FormatText(
                TextId::GuiDiagnosticsSampleTemplate,
                {std::to_wstring(statistics_.sample_files_hashed),
                 FormatByteCount(statistics_.sample_bytes_read),
                 std::to_wstring(statistics_.sample_failures),
                 std::to_wstring(statistics_.sample_rejected_candidates)}),
            FormatText(
                TextId::GuiDiagnosticsFullHashTemplate,
                {std::to_wstring(statistics_.full_hash_files_hashed),
                 std::to_wstring(statistics_.full_hash_reused),
                 FormatByteCount(statistics_.full_hash_bytes_read),
                 std::to_wstring(statistics_.full_hash_failures)}),
            FormatText(
                TextId::GuiDiagnosticsByteComparisonTemplate,
                {std::to_wstring(statistics_.byte_comparison_attempts),
                 FormatByteCount(statistics_.byte_comparison_bytes),
                 std::to_wstring(statistics_.byte_comparison_failures),
                 std::to_wstring(statistics_.byte_comparison_rejected_candidates)}),
            FormatText(
                TextId::GuiDiagnosticsConfirmedTemplate,
                {std::to_wstring(statistics_.confirmed_duplicate_groups),
                 std::to_wstring(statistics_.confirmed_duplicate_files),
                 FormatByteCount(statistics_.logical_duplicate_bytes)}),
        }};
    }

    void UpdateUiFont(const UINT dpi) {
        NONCLIENTMETRICSW metrics{};
        metrics.cbSize = sizeof(metrics);
        if (SystemParametersInfoForDpi(
                SPI_GETNONCLIENTMETRICS,
                sizeof(metrics),
                &metrics,
                0,
                dpi) == FALSE) {
            return;
        }
        HFONT replacement = CreateFontIndirectW(&metrics.lfMessageFont);
        if (replacement == nullptr) {
            return;
        }
        const HFONT previous = ui_font_;
        ui_font_ = replacement;
        if (summary_label_ != nullptr) {
            SendMessageW(summary_label_, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
        }
        for (const HWND control : summary_rows_) {
            if (control != nullptr) {
                SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
            }
        }
        for (const HWND control : {error_label_, errors_list_, close_button_}) {
            if (control != nullptr) {
                SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
            }
        }
        if (previous != nullptr) {
            DeleteObject(previous);
        }
    }

    void LayoutControls() const {
        RECT client{};
        GetClientRect(window_, &client);
        const UINT dpi = GetDpiForWindow(window_);
        const int margin = ScaleForDpi(10, dpi);
        const int gap = ScaleForDpi(5, dpi);
        const int row_height = (std::max)(ScaleForDpi(24, dpi), GetSystemMetricsForDpi(SM_CYVSCROLL, dpi));
        const int button_width = ScaleForDpi(88, dpi);
        const int width = client.right - client.left - margin * 2;
        const int bottom = client.bottom - margin;
        const int button_y = bottom - row_height;
        int y = margin;

        MoveWindow(summary_label_, margin, y, width, row_height, TRUE);
        y += row_height + gap;
        for (const HWND row : summary_rows_) {
            MoveWindow(row, margin, y, width, row_height, TRUE);
            y += row_height;
        }
        y += gap;
        MoveWindow(error_label_, margin, y, width, row_height, TRUE);
        y += row_height + gap;
        MoveWindow(errors_list_, margin, y, width, (std::max)(row_height * 3, button_y - y - gap), TRUE);
        MoveWindow(close_button_, client.right - margin - button_width, button_y, button_width, row_height, TRUE);
    }

    void CompleteAndDestroy() {
        const HWND closing_window = window_;
        if (ui_font_ != nullptr) {
            DeleteObject(ui_font_);
            ui_font_ = nullptr;
        }
        if (owner_ != nullptr && IsWindow(owner_) != FALSE) {
            SendMessageW(
                owner_,
                kScanDiagnosticsClosedMessage,
                reinterpret_cast<WPARAM>(this),
                reinterpret_cast<LPARAM>(closing_window));
        }
        window_ = nullptr;
        delete this;
    }

    HWND owner_{};
    HWND window_{};
    HWND summary_label_{};
    std::array<HWND, 7U> summary_rows_{};
    HWND error_label_{};
    HWND errors_list_{};
    HWND close_button_{};
    HFONT ui_font_{};
    ScanStatistics statistics_{};
    std::vector<ScanDiagnosticError> errors_{};
    bool showing_empty_error_message_{};
};

[[nodiscard]] bool HasContentRevalidation(const DuplicateGroup& group) {
    return (group.verification == DuplicateVerification::FullBlake3 ||
            group.verification == DuplicateVerification::ByteForByte) &&
           group.files.size() >= 2U && group.verified_identities.size() == group.files.size();
}

class CleanupSelectionDialog final {
public:
    CleanupSelectionDialog(const HWND owner, std::shared_ptr<const DuplicateGroup> group)
        : owner_(owner), group_(std::move(group)) {
    }

    ~CleanupSelectionDialog() {
        if (ui_font_ != nullptr) {
            DeleteObject(ui_font_);
        }
    }

    [[nodiscard]] HWND window() const noexcept {
        return window_;
    }

    [[nodiscard]] bool Create() {
        WNDCLASSEXW window_class{};
        window_class.cbSize = sizeof(window_class);
        window_class.style = CS_HREDRAW | CS_VREDRAW;
        window_class.lpfnWndProc = WindowProcedure;
        window_class.hInstance = GetModuleHandleW(nullptr);
        window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        window_class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        window_class.lpszClassName = kCleanupSelectionWindowClassName;
        if (RegisterClassExW(&window_class) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return false;
        }

        const UINT dpi = GetDpiForWindow(owner_);
        UpdateUiFont(dpi);
        window_ = CreateWindowExW(
            WS_EX_DLGMODALFRAME,
            kCleanupSelectionWindowClassName,
            Text(TextId::GuiCleanupSelectionTitle),
            WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN,
            CW_USEDEFAULT,
            CW_USEDEFAULT,
            ScaleForDpi(860, dpi),
            ScaleForDpi(520, dpi),
            owner_,
            nullptr,
            GetModuleHandleW(nullptr),
            this);
        if (window_ == nullptr) {
            return false;
        }
        g_active_cleanup_selection = window_;
        ShowWindow(window_, SW_SHOW);
        UpdateWindow(window_);
        return true;
    }

private:
    static LRESULT CALLBACK WindowProcedure(
        const HWND window,
        const UINT message,
        const WPARAM w_param,
        const LPARAM l_param) {
        CleanupSelectionDialog* self = reinterpret_cast<CleanupSelectionDialog*>(
            GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(l_param);
            self = static_cast<CleanupSelectionDialog*>(create->lpCreateParams);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->window_ = window;
        }
        return self != nullptr ? self->HandleMessage(message, w_param, l_param)
                               : DefWindowProcW(window, message, w_param, l_param);
    }

    LRESULT HandleMessage(const UINT message, const WPARAM w_param, const LPARAM l_param) {
        switch (message) {
        case WM_CREATE:
            return CreateControls() ? 0 : -1;
        case WM_SIZE:
            LayoutControls();
            return 0;
        case WM_GETMINMAXINFO: {
            auto* min_max = reinterpret_cast<MINMAXINFO*>(l_param);
            const UINT dpi = GetDpiForWindow(window_);
            min_max->ptMinTrackSize.x = ScaleForDpi(600, dpi);
            min_max->ptMinTrackSize.y = ScaleForDpi(360, dpi);
            return 0;
        }
        case WM_DPICHANGED: {
            UpdateUiFont(HIWORD(w_param));
            const auto* suggested = reinterpret_cast<const RECT*>(l_param);
            SetWindowPos(
                window_,
                nullptr,
                suggested->left,
                suggested->top,
                suggested->right - suggested->left,
                suggested->bottom - suggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
            LayoutControls();
            return 0;
        }
        case WM_SETTINGCHANGE:
        case WM_FONTCHANGE:
            UpdateUiFont(GetDpiForWindow(window_));
            LayoutControls();
            return 0;
        case WM_COMMAND:
            if (LOWORD(w_param) == IDOK) {
                BuildPlanAndClose();
            } else if (LOWORD(w_param) == IDCANCEL) {
                DestroyWindow(window_);
            }
            return 0;
        case WM_CTLCOLORSTATIC:
            SetBkMode(reinterpret_cast<HDC>(w_param), TRANSPARENT);
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        case WM_CTLCOLORBTN:
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        case WM_CLOSE:
            DestroyWindow(window_);
            return 0;
        case WM_NCDESTROY:
            CompleteAndDestroy();
            return 0;
        default:
            break;
        }
        return DefWindowProcW(window_, message, w_param, l_param);
    }

    [[nodiscard]] bool CreateControls() {
        const auto create = [&](const wchar_t* class_name,
                                const wchar_t* text,
                                const DWORD style,
                                const int id,
                                const DWORD extended_style = 0) {
            const HWND control = CreateWindowExW(
                extended_style,
                class_name,
                text,
                WS_CHILD | WS_VISIBLE | style,
                0,
                0,
                0,
                0,
                window_,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                nullptr,
                nullptr);
            if (control != nullptr && ui_font_ != nullptr) {
                SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
            }
            return control;
        };

        instruction_ = create(
            L"STATIC",
            Text(TextId::GuiCleanupSelectionInstruction),
            SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX,
            0);
        verification_ = create(
            L"STATIC",
            VerificationDescription().c_str(),
            SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX,
            0);
        files_ = create(
            WC_LISTVIEWW,
            L"",
            LVS_REPORT | LVS_SHOWSELALWAYS | LVS_SINGLESEL | WS_TABSTOP,
            kCleanupSelectionList,
            WS_EX_CLIENTEDGE);
        recycle_button_ = create(L"BUTTON", Text(TextId::GuiMoveToRecycleBin), BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK);
        cancel_button_ = create(L"BUTTON", Text(TextId::GuiCancel), BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL);
        if (instruction_ == nullptr || verification_ == nullptr || files_ == nullptr ||
            recycle_button_ == nullptr || cancel_button_ == nullptr) {
            return false;
        }

        ListView_SetExtendedListViewStyle(
            files_,
            LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
        SetWindowTheme(files_, L"Explorer", nullptr);
        AddColumn(0, Text(TextId::GuiColumnMoveToRecycleBin), ScaleForDpi(180, GetDpiForWindow(window_)));
        AddColumn(1, Text(TextId::GuiColumnPath), ScaleForDpi(600, GetDpiForWindow(window_)));
        for (std::size_t index = 0U; index < group_->files.size(); ++index) {
            LVITEMW item{};
            item.mask = LVIF_TEXT;
            item.iItem = static_cast<int>(index);
            item.pszText = const_cast<wchar_t*>(L"");
            const int inserted = ListView_InsertItem(files_, &item);
            if (inserted < 0) {
                return false;
            }
            const std::wstring path = group_->files[index].path.native();
            ListView_SetItemText(files_, inserted, 1, const_cast<wchar_t*>(path.c_str()));
            ListView_SetCheckState(files_, inserted, index != 0U);
        }
        ListView_SetItemState(files_, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        LayoutControls();
        return true;
    }

    void AddColumn(const int index, const wchar_t* title, const int width) const {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        column.pszText = const_cast<wchar_t*>(title);
        column.cx = width;
        column.iSubItem = index;
        ListView_InsertColumn(files_, index, &column);
    }

    [[nodiscard]] std::wstring VerificationDescription() const {
        if (!group_) {
            return Text(TextId::GuiVerificationInfoUnavailable);
        }
        switch (group_->verification) {
        case DuplicateVerification::SameSizeCandidate:
            return Text(TextId::GuiVerificationMetadataInfo);
        case DuplicateVerification::SampleHashCandidate:
            return Text(TextId::GuiVerificationSampleInfo);
        case DuplicateVerification::FullBlake3:
            return Text(TextId::GuiVerificationFullInfo);
        case DuplicateVerification::ByteForByte:
            return Text(TextId::GuiVerificationByteInfo);
        }
        return Text(TextId::GuiVerificationScanInfo);
    }

    void BuildPlanAndClose() {
        if (!group_ || group_->files.size() < 2U) {
            MessageBoxW(window_, Text(TextId::GuiCleanupGroupNoPath), Text(TextId::AppTitle), MB_OK | MB_ICONERROR);
            return;
        }

        auto plan = std::make_unique<CleanupPlan>();
        plan->group = group_;
        const int file_count = ListView_GetItemCount(files_);
        for (int index = 0; index < file_count; ++index) {
            if (ListView_GetCheckState(files_, index) == FALSE) {
                plan->retained_index = static_cast<std::size_t>(index);
                break;
            }
        }
        for (std::size_t index = 0U; index < group_->files.size(); ++index) {
            if (ListView_GetCheckState(files_, static_cast<int>(index)) != FALSE) {
                plan->target_indices.push_back(index);
            }
        }
        // A retained path may appear between two checked paths.  Do not stop
        // collecting targets at the first unchecked item; every checked path
        // belongs in the same cleanup plan.
        const bool has_retained = plan->target_indices.size() < group_->files.size();
        if (plan->target_indices.empty() || !has_retained) {
            MessageBoxW(
                window_,
                Text(TextId::GuiCleanupNoSelection),
                Text(TextId::AppTitle),
                MB_OK | MB_ICONWARNING);
            return;
        }
        for (const std::size_t target_index : plan->target_indices) {
            const auto item = HasContentRevalidation(*group_)
                ? MakeRecycleBinCleanupItem(*group_, target_index, plan->retained_index)
                : MakeUserSelectedRecycleBinCleanupItem(*group_, target_index, plan->retained_index);
            if (!item.has_value()) {
                MessageBoxW(
                    window_,
                    Text(TextId::GuiCleanupRequestBuildFailed),
                    Text(TextId::AppTitle),
                    MB_OK | MB_ICONERROR);
                return;
            }
        }

        const std::wstring confirmation = FormatText(
            TextId::GuiCleanupConfirmationTemplate,
            {std::to_wstring(plan->target_indices.size())});
        if (MessageBoxW(
                window_,
                confirmation.c_str(),
                Text(TextId::GuiCleanupConfirmationTitle),
                MB_OKCANCEL | MB_ICONWARNING) != IDOK) {
            return;
        }
        pending_plan_ = std::move(plan);
        DestroyWindow(window_);
    }

    void UpdateUiFont(const UINT dpi) {
        NONCLIENTMETRICSW metrics{};
        metrics.cbSize = sizeof(metrics);
        if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi) == FALSE) {
            return;
        }
        HFONT replacement = CreateFontIndirectW(&metrics.lfMessageFont);
        if (replacement == nullptr) {
            return;
        }
        const HFONT previous = ui_font_;
        ui_font_ = replacement;
        for (const HWND control : {instruction_, verification_, files_, recycle_button_, cancel_button_}) {
            if (control != nullptr) {
                SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
            }
        }
        if (previous != nullptr) {
            DeleteObject(previous);
        }
    }

    [[nodiscard]] int MeasureTextHeight() const {
        HDC device_context = GetDC(window_);
        if (device_context == nullptr) {
            return ScaleForDpi(16, GetDpiForWindow(window_));
        }
        const HGDIOBJ previous_font = SelectObject(device_context, ui_font_);
        TEXTMETRICW metrics{};
        GetTextMetricsW(device_context, &metrics);
        SelectObject(device_context, previous_font);
        ReleaseDC(window_, device_context);
        return metrics.tmHeight + metrics.tmExternalLeading;
    }

    void LayoutControls() const {
        if (window_ == nullptr || files_ == nullptr) {
            return;
        }
        RECT client{};
        GetClientRect(window_, &client);
        const UINT dpi = GetDpiForWindow(window_);
        const int margin = ScaleForDpi(10, dpi);
        const int gap = ScaleForDpi(6, dpi);
        const int text_height = (std::max)(MeasureTextHeight(), ScaleForDpi(12, dpi));
        const int row_height = (std::max)(ScaleForDpi(24, dpi), text_height + ScaleForDpi(8, dpi));
        const int button_width = (std::max)(ScaleForDpi(108, dpi), ScaleForDpi(4, dpi) * text_height);
        const int client_width = client.right - client.left;
        const int client_height = client.bottom - client.top;
        const int buttons_y = client_height - margin - row_height;
        const int list_y = margin + row_height * 2 + gap;
        const int list_height = (std::max)(row_height * 3, buttons_y - gap - list_y);
        MoveWindow(instruction_, margin, margin, client_width - margin * 2, row_height, TRUE);
        MoveWindow(verification_, margin, margin + row_height, client_width - margin * 2, row_height, TRUE);
        MoveWindow(files_, margin, list_y, client_width - margin * 2, list_height, TRUE);
        MoveWindow(cancel_button_, client_width - margin - button_width, buttons_y, button_width, row_height, TRUE);
        MoveWindow(recycle_button_, client_width - margin * 2 - button_width * 2 - gap, buttons_y, button_width * 2, row_height, TRUE);
        ListView_SetColumnWidth(files_, 0, ScaleForDpi(180, dpi));
        ListView_SetColumnWidth(files_, 1, LVSCW_AUTOSIZE_USEHEADER);
    }

    void CompleteAndDestroy() {
        const HWND completed_window = window_;
        window_ = nullptr;
        if (g_active_cleanup_selection == completed_window) {
            g_active_cleanup_selection = nullptr;
        }
        if (owner_ != nullptr && IsWindow(owner_) != FALSE) {
            if (pending_plan_) {
                CleanupPlan* result = pending_plan_.release();
                if (PostMessageW(owner_, kCleanupPlanMessage, 0, reinterpret_cast<LPARAM>(result)) == FALSE) {
                    delete result;
                }
            }
            SendMessageW(
                owner_,
                kCleanupSelectionClosedMessage,
                reinterpret_cast<WPARAM>(this),
                reinterpret_cast<LPARAM>(completed_window));
        }
        delete this;
    }

    HWND owner_{};
    HWND window_{};
    HWND instruction_{};
    HWND verification_{};
    HWND files_{};
    HWND recycle_button_{};
    HWND cancel_button_{};
    HFONT ui_font_{};
    std::shared_ptr<const DuplicateGroup> group_{};
    std::unique_ptr<CleanupPlan> pending_plan_{};
};

[[nodiscard]] std::wstring DescribeCleanupResult(const RecycleBinCleanupResult& result) {
    if (result.Recycled()) {
        return Text(TextId::GuiCleanupStatusMoved);
    }
    switch (result.status) {
    case RecycleBinCleanupStatus::ReadyForRecycle:
        return Text(TextId::GuiCleanupStatusReady);
    case RecycleBinCleanupStatus::InvalidRequest:
        return Text(TextId::GuiCleanupStatusInvalidRequest);
    case RecycleBinCleanupStatus::NotContentConfirmed:
        return Text(TextId::GuiCleanupStatusUnconfirmed);
    case RecycleBinCleanupStatus::Unavailable:
        return Text(TextId::GuiCleanupStatusUnavailable);
    case RecycleBinCleanupStatus::AccessDenied:
        return Text(TextId::GuiCleanupStatusAccessDenied);
    case RecycleBinCleanupStatus::UnsupportedFile:
        return Text(TextId::GuiCleanupStatusUnsupported);
    case RecycleBinCleanupStatus::ChangedSinceVerification:
        return Text(TextId::GuiCleanupStatusChanged);
    case RecycleBinCleanupStatus::ContentMismatch:
        return Text(TextId::GuiCleanupStatusMismatch);
    case RecycleBinCleanupStatus::Cancelled:
        return Text(TextId::GuiCleanupStatusCancelled);
    case RecycleBinCleanupStatus::RecycleBinUnavailable:
        return Text(TextId::GuiCleanupStatusRecycleUnavailable);
    case RecycleBinCleanupStatus::ShellFailure:
        return Text(TextId::GuiCleanupStatusShellFailed);
    case RecycleBinCleanupStatus::AuditFailure:
        return Text(TextId::GuiCleanupStatusAuditFailed);
    case RecycleBinCleanupStatus::IoError:
        return Text(TextId::GuiCleanupStatusIoFailed);
    case RecycleBinCleanupStatus::Recycled:
        return Text(TextId::GuiCleanupStatusIncomplete);
    }
    return Text(TextId::GuiCleanupStatusUnknown);
}

class CleanupResultsWindow final {
public:
    CleanupResultsWindow(
        const HWND owner,
        std::vector<CleanupHistoryEntry> entries,
        std::wstring summary)
        : owner_(owner), entries_(std::move(entries)), summary_(std::move(summary)) {
    }

    ~CleanupResultsWindow() {
        if (ui_font_ != nullptr) {
            DeleteObject(ui_font_);
        }
    }

    [[nodiscard]] HWND window() const noexcept {
        return window_;
    }

    [[nodiscard]] bool Create() {
        WNDCLASSEXW window_class{};
        window_class.cbSize = sizeof(window_class);
        window_class.style = CS_HREDRAW | CS_VREDRAW;
        window_class.lpfnWndProc = WindowProcedure;
        window_class.hInstance = GetModuleHandleW(nullptr);
        window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        window_class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        window_class.lpszClassName = kCleanupResultsWindowClassName;
        if (RegisterClassExW(&window_class) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return false;
        }

        const UINT dpi = GetDpiForWindow(owner_);
        UpdateUiFont(dpi);
        window_ = CreateWindowExW(
            WS_EX_DLGMODALFRAME,
            kCleanupResultsWindowClassName,
            Text(TextId::GuiCleanupHistoryTitle),
            WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN,
            CW_USEDEFAULT,
            CW_USEDEFAULT,
            ScaleForDpi(980, dpi),
            ScaleForDpi(560, dpi),
            owner_,
            nullptr,
            GetModuleHandleW(nullptr),
            this);
        if (window_ == nullptr) {
            return false;
        }
        ShowWindow(window_, SW_SHOW);
        UpdateWindow(window_);
        return true;
    }

    void Append(const CleanupHistoryEntry& entry) {
        if (entries_.size() == kMaximumCleanupHistoryEntries) {
            entries_.erase(entries_.begin());
            if (records_ != nullptr) {
                ListView_DeleteItem(records_, 0);
            }
        }
        entries_.push_back(entry);
        AppendRow(entries_.back());
    }

    void UpdateSummary(std::wstring summary) {
        summary_ = std::move(summary);
        if (summary_label_ != nullptr) {
            SetWindowTextW(summary_label_, summary_.c_str());
        }
    }

private:
    static LRESULT CALLBACK WindowProcedure(
        const HWND window,
        const UINT message,
        const WPARAM w_param,
        const LPARAM l_param) {
        CleanupResultsWindow* self = reinterpret_cast<CleanupResultsWindow*>(
            GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(l_param);
            self = static_cast<CleanupResultsWindow*>(create->lpCreateParams);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->window_ = window;
        }
        return self != nullptr ? self->HandleMessage(message, w_param, l_param)
                               : DefWindowProcW(window, message, w_param, l_param);
    }

    LRESULT HandleMessage(const UINT message, const WPARAM w_param, const LPARAM l_param) {
        switch (message) {
        case WM_CREATE:
            return CreateControls() ? 0 : -1;
        case WM_SIZE:
            LayoutControls();
            return 0;
        case WM_GETMINMAXINFO: {
            auto* min_max = reinterpret_cast<MINMAXINFO*>(l_param);
            const UINT dpi = GetDpiForWindow(window_);
            min_max->ptMinTrackSize.x = ScaleForDpi(700, dpi);
            min_max->ptMinTrackSize.y = ScaleForDpi(400, dpi);
            return 0;
        }
        case WM_DPICHANGED: {
            UpdateUiFont(HIWORD(w_param));
            const auto* suggested = reinterpret_cast<const RECT*>(l_param);
            SetWindowPos(
                window_,
                nullptr,
                suggested->left,
                suggested->top,
                suggested->right - suggested->left,
                suggested->bottom - suggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
            LayoutControls();
            return 0;
        }
        case WM_SETTINGCHANGE:
        case WM_FONTCHANGE:
            UpdateUiFont(GetDpiForWindow(window_));
            LayoutControls();
            return 0;
        case WM_COMMAND:
            if (LOWORD(w_param) == IDOK || LOWORD(w_param) == IDCANCEL) {
                DestroyWindow(window_);
            }
            return 0;
        case WM_CTLCOLORSTATIC:
            SetBkMode(reinterpret_cast<HDC>(w_param), TRANSPARENT);
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        case WM_CTLCOLORBTN:
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        case WM_CLOSE:
            DestroyWindow(window_);
            return 0;
        case WM_NCDESTROY:
            CompleteAndDestroy();
            return 0;
        default:
            break;
        }
        return DefWindowProcW(window_, message, w_param, l_param);
    }

    [[nodiscard]] bool CreateControls() {
        const auto create = [&](const wchar_t* class_name,
                                const wchar_t* text,
                                const DWORD style,
                                const int id,
                                const DWORD extended_style = 0) {
            const HWND control = CreateWindowExW(
                extended_style,
                class_name,
                text,
                WS_CHILD | WS_VISIBLE | style,
                0,
                0,
                0,
                0,
                window_,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                nullptr,
                nullptr);
            if (control != nullptr && ui_font_ != nullptr) {
                SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
            }
            return control;
        };
        summary_label_ = create(
            L"STATIC",
            summary_.c_str(),
            SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX,
            0);
        records_ = create(
            WC_LISTVIEWW,
            L"",
            LVS_REPORT | LVS_SHOWSELALWAYS | LVS_SINGLESEL | WS_TABSTOP,
            kCleanupResultsList,
            WS_EX_CLIENTEDGE);
        close_button_ = create(L"BUTTON", Text(TextId::GuiClose), BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK);
        if (summary_label_ == nullptr || records_ == nullptr || close_button_ == nullptr) {
            return false;
        }
        ListView_SetExtendedListViewStyle(
            records_,
            LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
        SetWindowTheme(records_, L"Explorer", nullptr);
        AddColumn(0, Text(TextId::GuiColumnResult), 150);
        AddColumn(1, Text(TextId::GuiColumnFileSize), 110);
        AddColumn(2, Text(TextId::GuiColumnPath), 360);
        AddColumn(3, Text(TextId::GuiColumnDetails), 280);
        for (const CleanupHistoryEntry& entry : entries_) {
            AppendRow(entry);
        }
        LayoutControls();
        return true;
    }

    void AddColumn(const int index, const wchar_t* title, const int width_at_96_dpi) const {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        column.pszText = const_cast<wchar_t*>(title);
        column.cx = ScaleForDpi(width_at_96_dpi, GetDpiForWindow(window_));
        column.iSubItem = index;
        ListView_InsertColumn(records_, index, &column);
    }

    void AppendRow(const CleanupHistoryEntry& entry) const {
        if (records_ == nullptr) {
            return;
        }
        const int row = ListView_GetItemCount(records_);
        const std::wstring result_text = DescribeCleanupResult(entry.result);
        LVITEMW item{};
        item.mask = LVIF_TEXT;
        item.iItem = row;
        item.pszText = const_cast<wchar_t*>(result_text.c_str());
        if (ListView_InsertItem(records_, &item) < 0) {
            return;
        }
        const std::wstring size = FormatByteCount(entry.logical_size);
        const std::wstring path = entry.path.native();
        std::wstring details = entry.result.message.empty()
            ? (entry.result.audit_written ? Text(TextId::GuiHistoryAuditWritten) : Text(TextId::GuiHistoryNoFurtherError))
            : entry.result.message;
        details += Text(TextId::GuiHistoryPhysicalEstimate);
        if (!entry.physical_estimate_complete) {
            details += Text(TextId::GuiHistoryIdentityIncomplete);
        } else {
            details += FormatText(
                TextId::GuiHistoryAfterSuccessTemplate,
                {FormatByteCount(entry.selected_estimated_reclaim_before_bytes),
                 FormatByteCount(entry.selected_estimated_reclaim_after_bytes)});
            if (!entry.result.Recycled()) {
                details += Text(TextId::GuiHistoryNotDeducted);
            }
        }
        ListView_SetItemText(records_, row, 1, const_cast<wchar_t*>(size.c_str()));
        ListView_SetItemText(records_, row, 2, const_cast<wchar_t*>(path.c_str()));
        ListView_SetItemText(records_, row, 3, const_cast<wchar_t*>(details.c_str()));
    }

    void UpdateUiFont(const UINT dpi) {
        NONCLIENTMETRICSW metrics{};
        metrics.cbSize = sizeof(metrics);
        if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi) == FALSE) {
            return;
        }
        HFONT replacement = CreateFontIndirectW(&metrics.lfMessageFont);
        if (replacement == nullptr) {
            return;
        }
        const HFONT previous = ui_font_;
        ui_font_ = replacement;
        for (const HWND control : {summary_label_, records_, close_button_}) {
            if (control != nullptr) {
                SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
            }
        }
        if (previous != nullptr) {
            DeleteObject(previous);
        }
    }

    [[nodiscard]] int MeasureTextHeight() const {
        HDC device_context = GetDC(window_);
        if (device_context == nullptr) {
            return ScaleForDpi(16, GetDpiForWindow(window_));
        }
        const HGDIOBJ previous_font = SelectObject(device_context, ui_font_);
        TEXTMETRICW metrics{};
        GetTextMetricsW(device_context, &metrics);
        SelectObject(device_context, previous_font);
        ReleaseDC(window_, device_context);
        return metrics.tmHeight + metrics.tmExternalLeading;
    }

    void LayoutControls() const {
        if (window_ == nullptr || records_ == nullptr) {
            return;
        }
        RECT client{};
        GetClientRect(window_, &client);
        const UINT dpi = GetDpiForWindow(window_);
        const int margin = ScaleForDpi(10, dpi);
        const int gap = ScaleForDpi(6, dpi);
        const int text_height = (std::max)(MeasureTextHeight(), ScaleForDpi(12, dpi));
        const int row_height = (std::max)(ScaleForDpi(24, dpi), text_height + ScaleForDpi(8, dpi));
        const int button_width = ScaleForDpi(100, dpi);
        const int client_width = client.right - client.left;
        const int client_height = client.bottom - client.top;
        const int button_y = client_height - margin - row_height;
        const int list_y = margin + row_height + gap;
        const int list_height = (std::max)(row_height * 3, button_y - gap - list_y);
        MoveWindow(summary_label_, margin, margin, client_width - margin * 2, row_height, TRUE);
        MoveWindow(records_, margin, list_y, client_width - margin * 2, list_height, TRUE);
        MoveWindow(close_button_, client_width - margin - button_width, button_y, button_width, row_height, TRUE);
    }

    void CompleteAndDestroy() {
        const HWND completed_window = window_;
        window_ = nullptr;
        if (owner_ != nullptr && IsWindow(owner_) != FALSE) {
            SendMessageW(
                owner_,
                kCleanupResultsClosedMessage,
                reinterpret_cast<WPARAM>(this),
                reinterpret_cast<LPARAM>(completed_window));
        }
        delete this;
    }

    HWND owner_{};
    HWND window_{};
    HWND summary_label_{};
    HWND records_{};
    HWND close_button_{};
    HFONT ui_font_{};
    std::vector<CleanupHistoryEntry> entries_{};
    std::wstring summary_{};
};

class MainWindow final {
public:
    ~MainWindow() {
        StopPreviewWorker();
        if (preview_bitmap_ != nullptr) {
            DeleteObject(preview_bitmap_);
            preview_bitmap_ = nullptr;
        }
        if (result_state_images_ != nullptr) {
            ImageList_Destroy(result_state_images_);
            result_state_images_ = nullptr;
        }
        if (ui_font_ != nullptr) {
            DeleteObject(ui_font_);
        }
    }

    [[nodiscard]] bool Create(const HINSTANCE instance, const int show_command) {
        const WNDCLASSEXW window_class{
            sizeof(window_class),
            CS_HREDRAW | CS_VREDRAW,
            WindowProcedure,
            0,
            0,
            instance,
            LoadIconW(nullptr, IDI_APPLICATION),
            LoadCursorW(nullptr, IDC_ARROW),
            reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1),
            nullptr,
            kWindowClassName,
            LoadIconW(nullptr, IDI_APPLICATION)};
        if (RegisterClassExW(&window_class) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return false;
        }

        const UINT initial_dpi = GetDpiForSystem();
        hwnd_ = CreateWindowExW(
            0,
            kWindowClassName,
            Text(TextId::AppTitle),
            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
            CW_USEDEFAULT,
            CW_USEDEFAULT,
            ScaleForDpi(1100, initial_dpi),
            ScaleForDpi(720, initial_dpi),
            nullptr,
            nullptr,
            instance,
            this);
        if (hwnd_ == nullptr) {
            return false;
        }
        ShowWindow(hwnd_, show_command);
        UpdateWindow(hwnd_);
        return true;
    }

private:
    static LRESULT CALLBACK WindowProcedure(
        const HWND window,
        const UINT message,
        const WPARAM w_param,
        const LPARAM l_param) {
        MainWindow* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(l_param);
            self = static_cast<MainWindow*>(create->lpCreateParams);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->hwnd_ = window;
        }
        return self != nullptr ? self->HandleMessage(message, w_param, l_param)
                               : DefWindowProcW(window, message, w_param, l_param);
    }

    LRESULT HandleMessage(const UINT message, const WPARAM w_param, const LPARAM l_param) {
        switch (message) {
        case WM_CREATE:
            return CreateControls() ? 0 : -1;
        case WM_SIZE:
            LayoutControls();
            return 0;
        case WM_GETMINMAXINFO: {
            auto* min_max = reinterpret_cast<MINMAXINFO*>(l_param);
            const UINT dpi = GetDpiForWindow(hwnd_);
            min_max->ptMinTrackSize.x = ScaleForDpi(720, dpi);
            min_max->ptMinTrackSize.y = ScaleForDpi(480, dpi);
            return 0;
        }
        case WM_DPICHANGED: {
            UpdateUiFont(HIWORD(w_param));
            RebuildResultStateImageList(HIWORD(w_param));
            const auto* suggested = reinterpret_cast<const RECT*>(l_param);
            SetWindowPos(
                hwnd_,
                nullptr,
                suggested->left,
                suggested->top,
                suggested->right - suggested->left,
                suggested->bottom - suggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
            LayoutControls();
            return 0;
        }
        case WM_SETTINGCHANGE:
        case WM_FONTCHANGE:
            UpdateUiFont(GetDpiForWindow(hwnd_));
            RebuildResultStateImageList(GetDpiForWindow(hwnd_));
            LayoutControls();
            return 0;
        case WM_CONTEXTMENU:
            if (reinterpret_cast<HWND>(w_param) == ListView_GetHeader(results_)) {
                POINT screen_point{
                    static_cast<short>(LOWORD(l_param)),
                    static_cast<short>(HIWORD(l_param))};
                if (screen_point.x == -1 && screen_point.y == -1) {
                    GetCursorPos(&screen_point);
                }
                ShowResultColumnContextMenu(screen_point);
                return 0;
            }
            if (reinterpret_cast<HWND>(w_param) == results_) {
                POINT screen_point{
                    static_cast<short>(LOWORD(l_param)),
                    static_cast<short>(HIWORD(l_param))};
                if (screen_point.x == -1 && screen_point.y == -1) {
                    GetCursorPos(&screen_point);
                }
                RECT header_rect{};
                const HWND header = ListView_GetHeader(results_);
                if (header != nullptr && GetWindowRect(header, &header_rect) != FALSE &&
                    PtInRect(&header_rect, screen_point) != FALSE) {
                    ShowResultColumnContextMenu(screen_point);
                    return 0;
                }
                POINT client_point = screen_point;
                if (LOWORD(l_param) == 0xFFFFU && HIWORD(l_param) == 0xFFFFU) {
                    const int selected = ListView_GetNextItem(results_, -1, LVNI_SELECTED);
                    if (selected >= 0) {
                        RECT row_rect{};
                        if (ListView_GetItemRect(results_, selected, &row_rect, LVIR_BOUNDS)) {
                            client_point.x = row_rect.left + ScaleForDpi(8, GetDpiForWindow(hwnd_));
                            client_point.y = row_rect.top + (row_rect.bottom - row_rect.top) / 2;
                            ClientToScreen(results_, &client_point);
                        }
                    }
                }
                ScreenToClient(results_, &client_point);
                LVHITTESTINFO hit{};
                hit.pt = client_point;
                const int item = ListView_SubItemHitTest(results_, &hit);
                if (item >= 0 && static_cast<std::size_t>(item) < result_display_rows_.size()) {
                    const ResultDisplayRow& row = result_display_rows_[static_cast<std::size_t>(item)];
                    if (row.kind == ResultRowKind::File) {
                        ShowResultFileContextMenu(
                            result_groups_[row.group_index]->files[row.file_index].path,
                            client_point);
                        return 0;
                    }
                }
                return 0;
            }
            break;
        case WM_COMMAND:
            HandleCommand(LOWORD(w_param), HIWORD(w_param));
            return 0;
        case WM_NOTIFY:
            return HandleNotify(reinterpret_cast<NMHDR*>(l_param));
        case WM_CTLCOLORSTATIC:
            SetBkMode(reinterpret_cast<HDC>(w_param), TRANSPARENT);
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        case WM_CTLCOLORBTN:
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        case WM_KEYDOWN:
            if (w_param == VK_F5) {
                StartScan();
                return 0;
            }
            if (w_param == VK_F6) {
                TogglePause();
                return 0;
            }
            if (w_param == VK_ESCAPE) {
                StopScan();
                return 0;
            }
            break;
        case kScanEventMessage:
            DrainPendingScanEvents();
            return 0;
        case kCleanupEventMessage:
            DrainPendingCleanupEvents();
            return 0;
        case WM_TIMER:
            if (w_param == kScanEventDrainTimer) {
                KillTimer(hwnd_, kScanEventDrainTimer);
                DrainPendingScanEvents();
                return 0;
            }
            if (w_param == kCleanupEventDrainTimer) {
                KillTimer(hwnd_, kCleanupEventDrainTimer);
                DrainPendingCleanupEvents();
                return 0;
            }
            break;
        case kRangeEditorResultMessage: {
            std::unique_ptr<RangeEditorResult> result(reinterpret_cast<RangeEditorResult*>(l_param));
            range_editor_window_ = nullptr;
            if (result) {
                custom_include_paths_ = std::move(result->include_paths);
                custom_exclude_paths_ = std::move(result->exclude_paths);
                SendMessageW(scope_combo_, CB_SETCURSEL, 2, 0);
                UpdateScopeControls();
            }
            return 0;
        }
        case kScanDiagnosticsClosedMessage:
            if (reinterpret_cast<ScanDiagnosticsWindow*>(w_param) == scan_diagnostics_ &&
                reinterpret_cast<HWND>(l_param) == scan_diagnostics_window_) {
                scan_diagnostics_ = nullptr;
                scan_diagnostics_window_ = nullptr;
            }
            return 0;
        case kCleanupPlanMessage: {
            std::unique_ptr<CleanupPlan> plan(reinterpret_cast<CleanupPlan*>(l_param));
            if (plan) {
                StartCleanup(std::move(*plan));
            }
            return 0;
        }
        case kCleanupSelectionClosedMessage:
            if (reinterpret_cast<HWND>(l_param) == cleanup_selection_window_) {
                cleanup_selection_window_ = nullptr;
            }
            return 0;
        case kCleanupResultsClosedMessage:
            if (reinterpret_cast<CleanupResultsWindow*>(w_param) == cleanup_results_ &&
                reinterpret_cast<HWND>(l_param) == cleanup_results_window_) {
                cleanup_results_ = nullptr;
                cleanup_results_window_ = nullptr;
            }
            return 0;
        case kPreviewReadyMessage: {
            std::unique_ptr<PreviewData> data(reinterpret_cast<PreviewData*>(l_param));
            ApplyPreviewData(std::move(data));
            return 0;
        }
        case WM_DESTROY:
            if (range_editor_window_ != nullptr && IsWindow(range_editor_window_) != FALSE) {
                DestroyWindow(range_editor_window_);
            }
            if (scan_diagnostics_window_ != nullptr && IsWindow(scan_diagnostics_window_) != FALSE) {
                DestroyWindow(scan_diagnostics_window_);
            }
            if (cleanup_selection_window_ != nullptr && IsWindow(cleanup_selection_window_) != FALSE) {
                DestroyWindow(cleanup_selection_window_);
            }
            if (cleanup_results_window_ != nullptr && IsWindow(cleanup_results_window_) != FALSE) {
                DestroyWindow(cleanup_results_window_);
            }
            StopCleanupAndDiscardPendingEvents();
            StopSessionAndDiscardPendingEvents();
            StopPreviewWorker();
            DiscardPendingPreviewMessages();
            if (ui_font_ != nullptr) {
                DeleteObject(ui_font_);
                ui_font_ = nullptr;
            }
            PostQuitMessage(0);
            return 0;
        default:
            break;
        }
        return DefWindowProcW(hwnd_, message, w_param, l_param);
    }

    [[nodiscard]] bool CreateControls() {
        UpdateUiFont(GetDpiForWindow(hwnd_));
        WNDCLASSEXW preview_class{};
        preview_class.cbSize = sizeof(preview_class);
        preview_class.style = CS_HREDRAW | CS_VREDRAW;
        preview_class.lpfnWndProc = PreviewPaneWindowProcedure;
        preview_class.hInstance = GetModuleHandleW(nullptr);
        preview_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        preview_class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        preview_class.lpszClassName = kPreviewPaneWindowClassName;
        if (RegisterClassExW(&preview_class) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return false;
        }
        const auto create = [&](const wchar_t* class_name, const wchar_t* text, const DWORD style, const int id) {
            const HWND control = CreateWindowExW(
                0,
                class_name,
                text,
                WS_CHILD | WS_VISIBLE | style,
                0,
                0,
                0,
                0,
                hwnd_,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                nullptr,
                nullptr);
            if (control != nullptr) {
                SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
            }
            return control;
        };

        scope_label_ = create(L"STATIC", Text(TextId::GuiScopeLabel), SS_LEFT | SS_CENTERIMAGE | SS_NOPREFIX, 0);
        scope_combo_ = create(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, kControlScope);
        SendMessageW(scope_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Text(TextId::GuiScopeAllIndexed)));
        SendMessageW(scope_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Text(TextId::GuiScopeSingleFolder)));
        SendMessageW(scope_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Text(TextId::GuiScopeCustom)));
        SendMessageW(scope_combo_, CB_SETCURSEL, 0, 0);
        scope_path_ = CreateWindowExW(
            0,
            L"COMBOBOX",
            L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_VSCROLL | WS_TABSTOP,
            0,
            0,
            0,
            0,
            hwnd_,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kControlScopePath)),
            nullptr,
            nullptr);
        if (scope_path_ != nullptr) {
            SendMessageW(scope_path_, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
        }
        browse_button_ = create(L"BUTTON", Text(TextId::GuiBrowse), BS_PUSHBUTTON | WS_TABSTOP, kControlBrowse);
        edit_range_button_ = create(L"BUTTON", Text(TextId::GuiEditRange), BS_PUSHBUTTON | WS_TABSTOP, kControlEditRange);

        minimum_size_label_ = create(L"STATIC", Text(TextId::GuiMinimumSizeLabel), SS_LEFT | SS_CENTERIMAGE | SS_NOPREFIX, 0);
        minimum_size_combo_ = create(L"COMBOBOX", L"", CBS_DROPDOWN | WS_VSCROLL | WS_TABSTOP, kControlMinimumSize);
        for (const wchar_t* option : {
                 Text(TextId::GuiMinimumSize1MiB),
                 Text(TextId::GuiMinimumSize10MiB),
                 Text(TextId::GuiMinimumSize100MiB),
                 Text(TextId::GuiMinimumSize1GiB),
                 Text(TextId::GuiUnlimited)}) {
            SendMessageW(minimum_size_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(option));
        }
        SendMessageW(minimum_size_combo_, CB_SETCURSEL, 0, 0);

        scan_order_label_ = create(L"STATIC", Text(TextId::GuiScanOrderLabel), SS_LEFT | SS_CENTERIMAGE | SS_NOPREFIX, 0);
        scan_order_combo_ = create(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, kControlScanOrder);
        SendMessageW(scan_order_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Text(TextId::GuiOrderDescending)));
        SendMessageW(scan_order_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Text(TextId::GuiOrderAscending)));
        SendMessageW(scan_order_combo_, CB_SETCURSEL, 0, 0);

        verification_label_ = create(L"STATIC", Text(TextId::GuiVerificationLabel), SS_LEFT | SS_CENTERIMAGE | SS_NOPREFIX, 0);
        verification_combo_ = create(
            L"COMBOBOX",
            L"",
            CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
            kControlVerificationMode);
        for (const wchar_t* option : {
                 Text(TextId::GuiVerificationMetadataOption),
                 Text(TextId::GuiVerificationSampleOption),
                 Text(TextId::GuiVerificationFullOption),
                 Text(TextId::GuiVerificationByteOption)}) {
            SendMessageW(verification_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(option));
        }
        SendMessageW(verification_combo_, CB_SETCURSEL, 2, 0);

        match_file_name_ = create(
            L"BUTTON",
            Text(TextId::GuiMatchFileName),
            BS_AUTOCHECKBOX | WS_TABSTOP,
            kControlMatchFileName);

        results_ = CreateWindowExW(
            WS_EX_CLIENTEDGE,
            WC_LISTVIEWW,
            nullptr,
            WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS,
            0,
            0,
            0,
            0,
            hwnd_,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kControlResults)),
            nullptr,
            nullptr);
        if (results_ == nullptr) {
            return false;
        }
        SendMessageW(results_, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
        ListView_SetExtendedListViewStyle(
            results_,
            LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
        // Keep the control native, but select the Explorer theme subclass so
        // its list and header follow the current Windows visual style.
        SetWindowTheme(results_, L"Explorer", nullptr);
        RebuildResultStateImageList(GetDpiForWindow(hwnd_));
        for (int index = 0; index < static_cast<int>(std::size(kResultColumns)); ++index) {
            AddResultColumn(index, kResultColumns[index]);
        }
        if (const HWND result_header = ListView_GetHeader(results_); result_header != nullptr) {
            SetWindowSubclass(
                result_header,
                ResultHeaderSubclassProcedure,
                kResultHeaderSubclassId,
                reinterpret_cast<DWORD_PTR>(this));
        }

        preview_pane_ = CreateWindowExW(
            WS_EX_CLIENTEDGE,
            kPreviewPaneWindowClassName,
            L"",
            WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
            0,
            0,
            0,
            0,
            hwnd_,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kControlPreviewPane)),
            nullptr,
            nullptr);
        if (preview_pane_ == nullptr) {
            return false;
        }
        const auto create_preview_child = [&](const wchar_t* text, const DWORD style, const int id) {
            const HWND control = CreateWindowExW(
                0,
                L"STATIC",
                text,
                WS_CHILD | WS_VISIBLE | style,
                0,
                0,
                0,
                0,
                preview_pane_,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                nullptr,
                nullptr);
            if (control != nullptr) {
                SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
            }
            return control;
        };
        preview_thumbnail_ = create_preview_child(
            L"",
            SS_BITMAP | SS_CENTERIMAGE,
            kControlPreviewThumbnail);
        preview_name_ = create_preview_child(
            Text(TextId::GuiPreviewNameNone),
            SS_LEFT | SS_ENDELLIPSIS | SS_NOPREFIX,
            kControlPreviewName);
        preview_type_ = create_preview_child(
            Text(TextId::GuiPreviewTypePrefix),
            SS_LEFT | SS_ENDELLIPSIS | SS_NOPREFIX,
            kControlPreviewType);
        preview_size_ = create_preview_child(
            Text(TextId::GuiPreviewSizePrefix),
            SS_LEFT | SS_ENDELLIPSIS | SS_NOPREFIX,
            kControlPreviewSize);
        preview_location_ = create_preview_child(
            Text(TextId::GuiPreviewLocationPrefix),
            SS_LEFT | SS_ENDELLIPSIS | SS_NOPREFIX,
            kControlPreviewLocation);
        preview_created_ = create_preview_child(
            Text(TextId::GuiPreviewCreatedPrefix),
            SS_LEFT | SS_ENDELLIPSIS | SS_NOPREFIX,
            kControlPreviewCreated);
        preview_modified_ = create_preview_child(
            Text(TextId::GuiPreviewModifiedPrefix),
            SS_LEFT | SS_ENDELLIPSIS | SS_NOPREFIX,
            kControlPreviewModified);
        if (preview_thumbnail_ == nullptr || preview_name_ == nullptr || preview_type_ == nullptr ||
            preview_size_ == nullptr || preview_location_ == nullptr ||
            preview_created_ == nullptr || preview_modified_ == nullptr) {
            return false;
        }

        logical_metric_ = create(
            L"STATIC",
            Text(TextId::GuiLogicalMetricInitial),
            SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX,
            0);
        reclaimable_metric_ = create(
            L"STATIC",
            Text(TextId::GuiReclaimableMetricInitial),
            SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX,
            0);
        selected_metric_ = create(
            L"STATIC",
            Text(TextId::GuiSelectedMetricNone),
            SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX,
            0);
        for (const HWND metric : {logical_metric_, reclaimable_metric_, selected_metric_}) {
            ShowWindow(metric, SW_HIDE);
        }
        status_ = CreateWindowExW(
            0,
            STATUSCLASSNAMEW,
            Text(TextId::GuiReady),
            WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
            0,
            0,
            0,
            0,
            hwnd_,
            nullptr,
            nullptr,
            nullptr);
        if (status_ == nullptr) {
            return false;
        }
        SendMessageW(status_, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
        SetWindowSubclass(
            status_,
            StatusBarSubclassProcedure,
            kStatusBarSubclassId,
            reinterpret_cast<DWORD_PTR>(this));

        CreateApplicationMenu();
        SetControlsForState(ScanState::Created);
        UpdateScopeControls();
        LayoutControls();
        return true;
    }

    void CreateApplicationMenu() {
        HMENU menu = CreateMenu();
        AppendMenuW(menu, MF_STRING, kCommandScanStart, Text(TextId::GuiMenuStart));
        AppendMenuW(menu, MF_STRING, kCommandScanPause, Text(TextId::GuiMenuPause));
        AppendMenuW(menu, MF_STRING, kCommandScanStop, Text(TextId::GuiMenuStop));
        AppendMenuW(menu, MF_STRING, kCommandScanDiagnostics, Text(TextId::GuiMenuDiagnostics));
        AppendMenuW(menu, MF_STRING, kCommandCleanupCheckedFiles, Text(TextId::GuiMenuCleanupChecked));
        AppendMenuW(menu, MF_STRING, kCommandCleanupHistory, Text(TextId::GuiMenuCleanupHistory));
        HMENU help_menu = CreatePopupMenu();
        AppendMenuW(help_menu, MF_STRING, kCommandAbout, Text(TextId::GuiMenuAbout));
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(help_menu), Text(TextId::GuiMenuHelp));
        SetMenu(hwnd_, menu);
    }

    [[nodiscard]] int MeasureTextWidth(const std::wstring_view text) const {
        HDC device_context = GetDC(hwnd_);
        if (device_context == nullptr) {
            return 0;
        }
        const HGDIOBJ previous_font = SelectObject(device_context, ui_font_);
        SIZE size{};
        GetTextExtentPoint32W(
            device_context,
            text.data(),
            static_cast<int>(text.size()),
            &size);
        SelectObject(device_context, previous_font);
        ReleaseDC(hwnd_, device_context);
        return size.cx;
    }

    [[nodiscard]] int MeasureTextHeight() const {
        HDC device_context = GetDC(hwnd_);
        if (device_context == nullptr) {
            return 0;
        }
        const HGDIOBJ previous_font = SelectObject(device_context, ui_font_);
        TEXTMETRICW metrics{};
        GetTextMetricsW(device_context, &metrics);
        SelectObject(device_context, previous_font);
        ReleaseDC(hwnd_, device_context);
        return metrics.tmHeight + metrics.tmExternalLeading;
    }

    [[nodiscard]] int ResultColumnWidth(const ResultColumnSpec& specification, const UINT dpi) const {
        return (std::max)(
            ScaleForDpi(specification.minimum_width_at_96_dpi, dpi),
            MeasureTextWidth(specification.title) + ScaleForDpi(20, dpi));
    }

    void UpdateResultColumnWidths(const UINT dpi) const {
        if (results_ == nullptr) {
            return;
        }
        for (int index = 0; index < static_cast<int>(std::size(kResultColumns)); ++index) {
            const bool visible = index < static_cast<int>(result_column_visible_.size())
                ? result_column_visible_[static_cast<std::size_t>(index)]
                : true;
            ListView_SetColumnWidth(
                results_,
                index,
                visible ? ResultColumnWidth(kResultColumns[index], dpi) : 0);
        }
    }

    void ToggleResultColumn(const std::size_t column_index) {
        if (column_index == 0U || column_index >= result_column_visible_.size() || results_ == nullptr) {
            return;
        }
        result_column_visible_[column_index] = !result_column_visible_[column_index];
        const UINT dpi = GetDpiForWindow(hwnd_);
        ListView_SetColumnWidth(
            results_,
            static_cast<int>(column_index),
            result_column_visible_[column_index] ? ResultColumnWidth(kResultColumns[column_index], dpi) : 0);
    }

    void ShowResultColumnContextMenu(const POINT screen_point) {
        if (results_ == nullptr) {
            return;
        }
        HMENU menu = CreatePopupMenu();
        if (menu == nullptr) {
            return;
        }
        for (std::size_t index = 1U; index < std::size(kResultColumns); ++index) {
            AppendMenuW(
                menu,
                MF_STRING | (result_column_visible_[index] ? MF_CHECKED : MF_UNCHECKED),
                static_cast<UINT_PTR>(kResultColumnToggleBase + static_cast<int>(index)),
                kResultColumns[index].title);
        }
        const UINT command = TrackPopupMenu(
            menu,
            TPM_RETURNCMD | TPM_RIGHTBUTTON,
            screen_point.x,
            screen_point.y,
            0,
            hwnd_,
            nullptr);
        DestroyMenu(menu);
        if (command >= static_cast<UINT>(kResultColumnToggleBase) &&
            command < static_cast<UINT>(kResultColumnToggleBase + static_cast<int>(std::size(kResultColumns)))) {
            ToggleResultColumn(static_cast<std::size_t>(command - kResultColumnToggleBase));
        }
    }

    [[nodiscard]] std::wstring GroupDriveSummary(const DuplicateGroup& group) const {
        std::vector<std::wstring> drives;
        for (const FileMetadata& file : group.files) {
            std::wstring drive = file.path.root_name().native();
            if (drive.empty()) {
                const std::wstring path = file.path.native();
                if (path.size() >= 2U && path[1] == L':') {
                    drive = path.substr(0, 2);
                }
            }
            if (drive.empty()) {
                continue;
            }
            const std::wstring normalized = Lowercase(drive);
            const bool already_present = std::any_of(
                drives.begin(),
                drives.end(),
                [&normalized](const std::wstring& existing) {
                    return Lowercase(existing) == normalized;
                });
            if (!already_present) {
                drives.push_back(std::move(drive));
            }
        }

        std::wstring summary;
        for (const std::wstring& drive : drives) {
            if (!summary.empty()) {
                summary += Text(TextId::DriveSeparator);
            }
            summary += drive;
        }
        return summary;
    }

    void ApplyUiFontToControls() const {
        if (ui_font_ == nullptr) {
            return;
        }
        for (const HWND control : {
                 scope_label_,
                 scope_combo_,
                 scope_path_,
                 browse_button_,
                 edit_range_button_,
                 minimum_size_label_,
                 minimum_size_combo_,
                 scan_order_label_,
                 scan_order_combo_,
                 verification_label_,
                 verification_combo_,
                 match_file_name_,
                 results_,
                 preview_pane_,
                 preview_thumbnail_,
                 preview_name_,
                 preview_type_,
                 preview_size_,
                 preview_location_,
                 preview_created_,
                 preview_modified_,
                 logical_metric_,
                 reclaimable_metric_,
                 selected_metric_,
                 status_}) {
            if (control != nullptr) {
                SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
            }
        }
    }

    void UpdateUiFont(const UINT dpi) {
        NONCLIENTMETRICSW non_client_metrics{};
        non_client_metrics.cbSize = sizeof(non_client_metrics);
        if (SystemParametersInfoForDpi(
                SPI_GETNONCLIENTMETRICS,
                sizeof(non_client_metrics),
                &non_client_metrics,
                0,
                dpi) == FALSE) {
            return;
        }
        HFONT replacement = CreateFontIndirectW(&non_client_metrics.lfMessageFont);
        if (replacement == nullptr) {
            return;
        }
        const HFONT previous = ui_font_;
        ui_font_ = replacement;
        ApplyUiFontToControls();
        UpdateResultColumnWidths(dpi);
        if (previous != nullptr) {
            DeleteObject(previous);
        }
    }

    void AddResultColumn(const int index, const ResultColumnSpec& specification) {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        column.pszText = const_cast<wchar_t*>(specification.title);
        column.cx = ResultColumnWidth(specification, GetDpiForWindow(hwnd_));
        column.iSubItem = index;
        ListView_InsertColumn(results_, index, &column);
    }

    [[nodiscard]] static int ResultCheckboxSide(const UINT dpi) {
        return (std::max)(
            ScaleForDpi(13, dpi),
            (std::max)(
                GetSystemMetricsForDpi(SM_CXMENUCHECK, dpi),
                GetSystemMetricsForDpi(SM_CYMENUCHECK, dpi)));
    }

    [[nodiscard]] static int ResultCheckboxLeftInset(const UINT dpi) {
        // Match the list-view state image's left inset instead of centering
        // the header glyph in the whole first cell.
        // The list view reserves one additional device pixel for its own
        // left edge; retain that physical pixel after DPI scaling.
        return ScaleForDpi(2, dpi) + 1;
    }

    void RebuildResultStateImageList(const UINT dpi) {
        if (results_ == nullptr) {
            return;
        }
        if (result_state_images_ != nullptr) {
            ListView_SetImageList(results_, nullptr, LVSIL_STATE);
            ImageList_Destroy(result_state_images_);
            result_state_images_ = nullptr;
        }

        const int side = ResultCheckboxSide(dpi);
        if (side <= 0) {
            return;
        }
        HIMAGELIST image_list = ImageList_Create(side, side, ILC_COLOR32, 3, 0);
        if (image_list == nullptr) {
            return;
        }

        HTHEME theme = OpenThemeData(results_, L"Button");
        bool success = true;
        for (const int state : {CBS_UNCHECKEDNORMAL, CBS_MIXEDNORMAL, CBS_CHECKEDNORMAL}) {
            HDC device_context = CreateCompatibleDC(nullptr);
            if (device_context == nullptr) {
                success = false;
                break;
            }
            BITMAPINFO bitmap_info{};
            bitmap_info.bmiHeader.biSize = sizeof(bitmap_info.bmiHeader);
            bitmap_info.bmiHeader.biWidth = side;
            bitmap_info.bmiHeader.biHeight = -side;
            bitmap_info.bmiHeader.biPlanes = 1;
            bitmap_info.bmiHeader.biBitCount = 32;
            bitmap_info.bmiHeader.biCompression = BI_RGB;
            void* pixels = nullptr;
            HBITMAP bitmap = CreateDIBSection(
                device_context,
                &bitmap_info,
                DIB_RGB_COLORS,
                &pixels,
                nullptr,
                0);
            if (bitmap == nullptr || pixels == nullptr) {
                if (bitmap != nullptr) {
                    DeleteObject(bitmap);
                }
                DeleteDC(device_context);
                success = false;
                break;
            }
            const std::size_t pixel_count = static_cast<std::size_t>(side) * static_cast<std::size_t>(side);
            std::fill_n(static_cast<std::uint32_t*>(pixels), pixel_count, 0x00FFFFFFU);
            const HGDIOBJ previous_bitmap = SelectObject(device_context, bitmap);
            RECT bounds{0, 0, side, side};
            HRESULT draw_result = E_FAIL;
            if (theme != nullptr) {
                draw_result = DrawThemeBackground(
                    theme,
                    device_context,
                    BP_CHECKBOX,
                    state,
                    &bounds,
                    nullptr);
            }
            if (FAILED(draw_result)) {
                UINT frame_state = state == CBS_MIXEDNORMAL ? DFCS_BUTTON3STATE : DFCS_BUTTONCHECK;
                if (state == CBS_CHECKEDNORMAL) {
                    frame_state |= DFCS_CHECKED;
                }
                DrawFrameControl(device_context, &bounds, DFC_BUTTON, frame_state);
            }
            SelectObject(device_context, previous_bitmap);
            // GDI drawing into a 32-bit DIB does not consistently populate the
            // alpha channel. Treat the white canvas as transparent and retain
            // all non-white theme pixels for the state image list.
            auto* pixel_values = static_cast<std::uint32_t*>(pixels);
            for (std::size_t index = 0U; index < pixel_count; ++index) {
                const std::uint32_t rgb = pixel_values[index] & 0x00FFFFFFU;
                pixel_values[index] = rgb == 0x00FFFFFFU ? 0U : (rgb | 0xFF000000U);
            }
            const int added = ImageList_Add(image_list, bitmap, nullptr);
            DeleteObject(bitmap);
            DeleteDC(device_context);
            if (added < 0) {
                success = false;
                break;
            }
        }
        if (theme != nullptr) {
            CloseThemeData(theme);
        }
        if (!success) {
            ImageList_Destroy(image_list);
            return;
        }
        result_state_images_ = image_list;
        ListView_SetImageList(results_, result_state_images_, LVSIL_STATE);
    }

    static void SetComboBoxSelectionHeight(const HWND combo_box, const int height) {
        if (combo_box != nullptr) {
            // -1 selects the edit/static selection field rather than a list
            // item. Without this, a themed combo can paint a shorter visible
            // field inside the row-sized HWND at high DPI.
            SendMessageW(
                combo_box,
                CB_SETITEMHEIGHT,
                static_cast<WPARAM>(-1),
                height);
        }
    }

    void LayoutControls() {
        if (status_ == nullptr) {
            return;
        }
        RECT client{};
        GetClientRect(hwnd_, &client);
        const UINT dpi = GetDpiForWindow(hwnd_);
        const int margin = ScaleForDpi(8, dpi);
        const int gap = ScaleForDpi(3, dpi);
        const int client_width = static_cast<int>(client.right - client.left);
        const int client_height = static_cast<int>(client.bottom - client.top);
        const int right = client_width - margin;

        // All visible child windows share this line box. Deriving it from the
        // current DPI-scaled message font keeps labels, edits, buttons,
        // checkboxes, and combo boxes on one optical baseline.
        const int text_height = (std::max)(MeasureTextHeight(), ScaleForDpi(12, dpi));
        const int row_height = (std::max)({
            ScaleForDpi(22, dpi),
            text_height + ScaleForDpi(7, dpi),
            GetSystemMetricsForDpi(SM_CYVSCROLL, dpi) + ScaleForDpi(4, dpi)});
        const int label_padding = ScaleForDpi(6, dpi);
        const int combo_insets = ScaleForDpi(16, dpi) + GetSystemMetricsForDpi(SM_CXVSCROLL, dpi);
        const auto label_width = [&](const std::wstring_view text) {
            return MeasureTextWidth(text) + label_padding;
        };
        const int scope_label_width = label_width(Text(TextId::GuiScopeLabel));
        const int minimum_size_label_width = label_width(Text(TextId::GuiMinimumSizeLabel));
        const int scan_order_label_width = label_width(Text(TextId::GuiScanOrderLabel));
        const int verification_label_width = label_width(Text(TextId::GuiVerificationLabel));
        const int scope_width = (std::max)(
            ScaleForDpi(168, dpi),
            MeasureTextWidth(Text(TextId::GuiScopeAllIndexed)) + combo_insets);
        const int browse_width = (std::max)(
            ScaleForDpi(72, dpi),
            MeasureTextWidth(Text(TextId::GuiBrowse)) + ScaleForDpi(20, dpi));
        const int edit_range_width = (std::max)(
            ScaleForDpi(88, dpi),
            MeasureTextWidth(Text(TextId::GuiEditRange)) + ScaleForDpi(20, dpi));
        const int minimum_combo_width = (std::max)(
            ScaleForDpi(118, dpi),
            MeasureTextWidth(Text(TextId::GuiMinimumSize100MiB)) + combo_insets);
        const int match_file_name_width =
            MeasureTextWidth(Text(TextId::GuiMatchFileName)) + GetSystemMetricsForDpi(SM_CXMENUCHECK, dpi) + ScaleForDpi(8, dpi);
        const int order_combo_width = (std::max)(
            ScaleForDpi(160, dpi),
            MeasureTextWidth(Text(TextId::GuiOrderAscending)) + combo_insets);
        const int verification_combo_width = (std::max)(
            ScaleForDpi(200, dpi),
            MeasureTextWidth(Text(TextId::GuiVerificationByteOption)) + combo_insets);

        const int first_row_y = margin;
        const int second_row_y = first_row_y + row_height + gap;
        const int minimum_combo_x = margin + minimum_size_label_width;
        const int match_file_name_x = minimum_combo_x + minimum_combo_width + gap;
        const int order_label_x = match_file_name_x + match_file_name_width + gap;
        const int order_combo_x = order_label_x + scan_order_label_width;
        const int verification_label_x = order_combo_x + order_combo_width + gap;
        const bool verification_fits_second_row =
            verification_label_x + verification_label_width + verification_combo_width <= right;
        const int verification_y = verification_fits_second_row
            ? second_row_y
            : second_row_y + row_height + gap;
        const int verification_x = verification_fits_second_row ? verification_label_x : margin;
        const int controls_bottom = verification_y + row_height;
        SendMessageW(status_, SB_SETMINHEIGHT, row_height, 0);
        SendMessageW(status_, WM_SIZE, 0, 0);
        UpdateStatusBar();
        RECT status_rect{};
        GetWindowRect(status_, &status_rect);
        const int status_height = status_rect.bottom - status_rect.top;
        const int list_y = controls_bottom;
        const int body_height = (std::max)(0, client_height - status_height - list_y);
        const int splitter_width = ScaleForDpi(5, dpi);
        const int preview_width = ScaleForDpi(300, dpi);
        const int minimum_results_width = ScaleForDpi(520, dpi);
        const bool preview_fits = preview_visible_ &&
            client_width >= minimum_results_width + splitter_width + preview_width;
        const int visible_preview_width = preview_fits ? preview_width : 0;
        const int visible_splitter_width = preview_fits ? splitter_width : 0;
        const int list_width = (std::max)(0, client_width - visible_preview_width - visible_splitter_width);

        SetComboBoxSelectionHeight(scope_combo_, row_height);
        SetComboBoxSelectionHeight(scope_path_, row_height);
        SetComboBoxSelectionHeight(minimum_size_combo_, row_height);
        SetComboBoxSelectionHeight(scan_order_combo_, row_height);
        SetComboBoxSelectionHeight(verification_combo_, row_height);

        MoveWindow(scope_label_, margin, first_row_y, scope_label_width, row_height, TRUE);
        MoveWindow(scope_combo_, margin + scope_label_width, first_row_y, scope_width, row_height, TRUE);
        const int path_x = margin + scope_label_width + scope_width + gap;
        const LRESULT scope_selection = SendMessageW(scope_combo_, CB_GETCURSEL, 0, 0);
        const bool specific_folder = scope_selection == 1;
        const bool custom_range = scope_selection == 2;
        const int action_width = specific_folder ? browse_width : custom_range ? edit_range_width : 0;
        const int path_width = (std::max)(0, right - path_x - action_width - (action_width > 0 ? gap : 0));
        MoveWindow(scope_path_, path_x, first_row_y, path_width, row_height, TRUE);
        MoveWindow(
            browse_button_,
            right - browse_width,
            first_row_y,
            browse_width,
            row_height,
            TRUE);
        MoveWindow(edit_range_button_, right - edit_range_width, first_row_y, edit_range_width, row_height, TRUE);

        MoveWindow(minimum_size_label_, margin, second_row_y, minimum_size_label_width, row_height, TRUE);
        MoveWindow(minimum_size_combo_, minimum_combo_x, second_row_y, minimum_combo_width, row_height, TRUE);
        MoveWindow(match_file_name_, match_file_name_x, second_row_y, match_file_name_width, row_height, TRUE);
        MoveWindow(scan_order_label_, order_label_x, second_row_y, scan_order_label_width, row_height, TRUE);
        MoveWindow(scan_order_combo_, order_combo_x, second_row_y, order_combo_width, row_height, TRUE);
        MoveWindow(verification_label_, verification_x, verification_y, verification_label_width, row_height, TRUE);
        MoveWindow(verification_combo_, verification_x + verification_label_width, verification_y, verification_combo_width, row_height, TRUE);

        // The virtual result list is the main window body. Keep it flush with
        // the client edges so the layout reads like Everything rather than a
        // bordered panel floating inside a metrics area.
        MoveWindow(results_, 0, list_y, list_width, body_height, TRUE);
        ShowWindow(preview_pane_, preview_fits ? SW_SHOWNA : SW_HIDE);
        if (preview_fits) {
            const int preview_x = list_width + visible_splitter_width;
            MoveWindow(preview_pane_, preview_x, list_y, visible_preview_width, body_height, TRUE);
            RECT preview_client{};
            GetClientRect(preview_pane_, &preview_client);
            const int preview_padding = ScaleForDpi(12, dpi);
            const int preview_inner_width = (std::max)(0, static_cast<int>(preview_client.right) - 2 * preview_padding);
            const int previous_thumbnail_request_width = preview_thumbnail_request_width_;
            preview_thumbnail_request_width_ = preview_inner_width;
            const int thumbnail_gap = gap;
            const int thumbnail_y = preview_padding;
            const int detail_height = (std::max)(MeasureTextHeight() + ScaleForDpi(4, dpi), row_height);
            const int detail_space = detail_height * 6;
            const int thumbnail_height = (std::min)(
                preview_inner_width,
                (std::max)(
                    0,
                    static_cast<int>(preview_client.bottom) - thumbnail_y - preview_padding -
                        detail_space - thumbnail_gap));
            MoveWindow(
                preview_thumbnail_,
                preview_padding,
                thumbnail_y,
                preview_inner_width,
                thumbnail_height,
                TRUE);
            int details_y = thumbnail_y + thumbnail_height + gap;
            for (const HWND detail : {
                     preview_name_,
                     preview_type_,
                     preview_size_,
                     preview_location_,
                     preview_created_,
                     preview_modified_}) {
                MoveWindow(detail, preview_padding, details_y, preview_inner_width, detail_height, TRUE);
                details_y += detail_height;
            }
            if (previous_thumbnail_request_width != 0 &&
                previous_thumbnail_request_width != preview_inner_width) {
                UpdatePreviewFromSelection();
            }
        } else {
            preview_thumbnail_request_width_ = 0;
        }
        for (const HWND metric : {logical_metric_, reclaimable_metric_, selected_metric_}) {
            ShowWindow(metric, SW_HIDE);
        }
    }

    void TogglePreviewPane() {
        preview_visible_ = !preview_visible_;
        LayoutControls();
        if (status_ != nullptr) {
            const RECT icon_rect = PreviewStatusIconRect();
            InvalidateRect(status_, &icon_rect, FALSE);
        }
        UpdatePreviewFromSelection();
    }

    void HandleCommand(const int command, const int notification) {
        if (command >= kResultColumnToggleBase &&
            command < kResultColumnToggleBase + static_cast<int>(std::size(kResultColumns))) {
            ToggleResultColumn(static_cast<std::size_t>(command - kResultColumnToggleBase));
            return;
        }
        switch (command) {
        case kCommandScanStart:
            StartScan();
            return;
        case kCommandScanPause:
            TogglePause();
            return;
        case kCommandScanStop:
            StopScan();
            return;
        case kCommandScanDiagnostics:
            ShowScanDiagnostics();
            return;
        case kCommandCleanupCheckedFiles:
            ShowCleanupSelection();
            return;
        case kCommandCleanupHistory:
            ShowCleanupHistory();
            return;
        case kCommandAbout:
            MessageBoxW(
                hwnd_,
                Text(TextId::GuiAboutText),
                Text(TextId::AppTitle),
                MB_OK | MB_ICONINFORMATION);
            return;
        case kControlScope:
            if (notification == CBN_SELCHANGE) {
                UpdateScopeControls();
            }
            return;
        case kControlScopePath:
            if (SendMessageW(scope_combo_, CB_GETCURSEL, 0, 0) == 2) {
                UpdateCustomRangeSummary();
            }
            return;
        case kControlBrowse:
            BrowseForScope();
            return;
        case kControlEditRange:
            EditCustomRange();
            return;
        default:
            return;
        }
    }

    void OpenResultFile(const std::filesystem::path& path) {
        if (path.empty()) {
            return;
        }
        const HINSTANCE result = ShellExecuteW(
            hwnd_,
            L"open",
            path.c_str(),
            nullptr,
            nullptr,
            SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(result) <= 32) {
            SetStatus(FormatText(TextId::GuiOpenDefaultFailedTemplate, {path.native()}));
        }
    }

    void OpenResultPath(const std::filesystem::path& path) {
        const std::filesystem::path folder = path.parent_path();
        if (folder.empty()) {
            SetStatus(FormatText(TextId::GuiLocatePathFailedTemplate, {path.native()}));
            return;
        }
        const HINSTANCE result = ShellExecuteW(
            hwnd_,
            L"open",
            folder.c_str(),
            nullptr,
            nullptr,
            SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(result) <= 32) {
            SetStatus(FormatText(TextId::GuiOpenFolderFailedTemplate, {folder.native()}));
        }
    }

    [[nodiscard]] HBITMAP LoadPreviewBitmap(const std::filesystem::path& path, const int side) const {
        if (path.empty() || side <= 0) {
            return nullptr;
        }
        const HRESULT com_result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const bool uninitialize_com = SUCCEEDED(com_result);
        if (FAILED(com_result) && com_result != RPC_E_CHANGED_MODE) {
            return nullptr;
        }

        IShellItem* shell_item = nullptr;
        IShellItemImageFactory* image_factory = nullptr;
        HBITMAP bitmap = nullptr;
        const auto cleanup = [&] {
            if (image_factory != nullptr) {
                image_factory->Release();
            }
            if (shell_item != nullptr) {
                shell_item->Release();
            }
            if (uninitialize_com) {
                CoUninitialize();
            }
        };

        HRESULT result = SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&shell_item));
        if (SUCCEEDED(result) && shell_item != nullptr) {
            result = shell_item->QueryInterface(IID_PPV_ARGS(&image_factory));
        }
        if (SUCCEEDED(result) && image_factory != nullptr) {
            const SIZE requested_size{side, side};
            constexpr SIIGBF thumbnail_flags =
                static_cast<SIIGBF>(SIIGBF_BIGGERSIZEOK | SIIGBF_RESIZETOFIT | SIIGBF_THUMBNAILONLY);
            result = image_factory->GetImage(requested_size, thumbnail_flags, &bitmap);
            if (FAILED(result) || bitmap == nullptr) {
                // Files without a registered thumbnail handler still have a
                // useful Explorer-style shell icon.
                bitmap = nullptr;
                result = image_factory->GetImage(
                    requested_size,
                    static_cast<SIIGBF>(SIIGBF_BIGGERSIZEOK | SIIGBF_RESIZETOFIT | SIIGBF_ICONONLY),
                    &bitmap);
            }
        }
        cleanup();
        return SUCCEEDED(result) ? bitmap : nullptr;
    }

    [[nodiscard]] HBITMAP FitPreviewBitmap(HBITMAP bitmap, const int box_side) const {
        if (bitmap == nullptr || box_side <= 0) {
            return bitmap;
        }
        BITMAP source_info{};
        if (GetObjectW(bitmap, sizeof(source_info), &source_info) == 0 ||
            source_info.bmWidth <= 0 || source_info.bmHeight <= 0) {
            return bitmap;
        }

        int target_width = box_side;
        int target_height = box_side;
        if (source_info.bmWidth >= source_info.bmHeight) {
            target_height = (std::max)(
                1,
                MulDiv(source_info.bmHeight, box_side, source_info.bmWidth));
        } else {
            target_width = (std::max)(
                1,
                MulDiv(source_info.bmWidth, box_side, source_info.bmHeight));
        }
        if (target_width == source_info.bmWidth && target_height == source_info.bmHeight) {
            return bitmap;
        }

        HDC screen = GetDC(nullptr);
        if (screen == nullptr) {
            return bitmap;
        }
        HDC source = CreateCompatibleDC(screen);
        HDC target = CreateCompatibleDC(screen);
        HBITMAP scaled = CreateCompatibleBitmap(screen, target_width, target_height);
        if (source == nullptr || target == nullptr || scaled == nullptr) {
            if (scaled != nullptr) {
                DeleteObject(scaled);
            }
            if (source != nullptr) {
                DeleteDC(source);
            }
            if (target != nullptr) {
                DeleteDC(target);
            }
            ReleaseDC(nullptr, screen);
            return bitmap;
        }

        const HGDIOBJ previous_source = SelectObject(source, bitmap);
        const HGDIOBJ previous_target = SelectObject(target, scaled);
        SetStretchBltMode(target, HALFTONE);
        SetBrushOrgEx(target, 0, 0, nullptr);
        const BOOL stretch_result = StretchBlt(
            target,
            0,
            0,
            target_width,
            target_height,
            source,
            0,
            0,
            source_info.bmWidth,
            source_info.bmHeight,
            SRCCOPY);
        SelectObject(source, previous_source);
        SelectObject(target, previous_target);
        DeleteDC(source);
        DeleteDC(target);
        ReleaseDC(nullptr, screen);
        if (stretch_result == FALSE) {
            DeleteObject(scaled);
            return bitmap;
        }
        DeleteObject(bitmap);
        return scaled;
    }

    void SetPreviewBitmap(HBITMAP bitmap) {
        if (preview_thumbnail_ == nullptr) {
            if (bitmap != nullptr) {
                DeleteObject(bitmap);
            }
            return;
        }
        if (preview_bitmap_ != nullptr) {
            SendMessageW(preview_thumbnail_, STM_SETIMAGE, IMAGE_BITMAP, 0);
            DeleteObject(preview_bitmap_);
            preview_bitmap_ = nullptr;
        }
        preview_bitmap_ = bitmap;
        SendMessageW(
            preview_thumbnail_,
            STM_SETIMAGE,
            IMAGE_BITMAP,
            reinterpret_cast<LPARAM>(preview_bitmap_));
    }

    void ClearPreview() {
        preview_selection_key_.reset();
        preview_request_width_ = 0;
        SetPreviewBitmap(nullptr);
        if (preview_name_ != nullptr) {
            SetWindowTextW(preview_name_, Text(TextId::GuiPreviewNameNone));
        }
        if (preview_type_ != nullptr) {
            SetWindowTextW(preview_type_, Text(TextId::GuiPreviewTypePrefix));
        }
        if (preview_size_ != nullptr) {
            SetWindowTextW(preview_size_, Text(TextId::GuiPreviewSizePrefix));
        }
        if (preview_location_ != nullptr) {
            SetWindowTextW(preview_location_, Text(TextId::GuiPreviewLocationPrefix));
        }
        if (preview_created_ != nullptr) {
            SetWindowTextW(preview_created_, Text(TextId::GuiPreviewCreatedPrefix));
        }
        if (preview_modified_ != nullptr) {
            SetWindowTextW(preview_modified_, Text(TextId::GuiPreviewModifiedPrefix));
        }
    }

    [[nodiscard]] std::unique_ptr<PreviewData> BuildPreviewData(
        const FileMetadata& file,
        const std::uint64_t generation,
        const int thumbnail_side) const {
        auto data = std::make_unique<PreviewData>();
        data->generation = generation;
        const std::filesystem::path& path = file.path;
        data->name = path.filename().empty() ? path.native() : path.filename().native();
        data->location = path.parent_path().native();
        WIN32_FILE_ATTRIBUTE_DATA attributes{};
        const bool attributes_available =
            GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attributes) != FALSE;
        std::uint64_t size = file.size;
        FILETIME created_time{};
        FILETIME modified_time = file.modified_time;
        if (attributes_available) {
            const ULARGE_INTEGER file_size{
                attributes.nFileSizeLow,
                attributes.nFileSizeHigh};
            size = file_size.QuadPart;
            created_time = attributes.ftCreationTime;
            modified_time = attributes.ftLastWriteTime;
        }

        SHFILEINFOW file_info{};
        if (SHGetFileInfoW(
                path.c_str(),
                0,
                &file_info,
                sizeof(file_info),
                SHGFI_TYPENAME) != 0) {
            data->type = file_info.szTypeName;
        }
        if (data->type.empty()) {
            data->type = path.extension().native();
            if (data->type.empty()) {
                data->type = Text(TextId::GuiPreviewFileType);
            }
        }
        data->size = FormatByteCount(size);
        data->created = FormatFileTimeForPreview(created_time);
        data->modified = FormatFileTimeForPreview(modified_time);
        data->bitmap = FitPreviewBitmap(LoadPreviewBitmap(path, thumbnail_side), thumbnail_side);
        return data;
    }

    void StopPreviewWorker() {
        ++preview_generation_;
        if (preview_worker_.joinable()) {
            preview_worker_.request_stop();
            preview_worker_.join();
        }
    }

    void DiscardPendingPreviewMessages() {
        MSG message{};
        while (PeekMessageW(
                   &message,
                   hwnd_,
                   kPreviewReadyMessage,
                   kPreviewReadyMessage,
                   PM_REMOVE) != FALSE) {
            std::unique_ptr<PreviewData> data(reinterpret_cast<PreviewData*>(message.lParam));
            if (data && data->bitmap != nullptr) {
                DeleteObject(data->bitmap);
                data->bitmap = nullptr;
            }
        }
    }

    void ApplyPreviewData(std::unique_ptr<PreviewData> data) {
        if (!data) {
            return;
        }
        if (data->generation != preview_generation_) {
            if (data->bitmap != nullptr) {
                DeleteObject(data->bitmap);
            }
            return;
        }
        SetWindowTextW(preview_name_, (std::wstring(Text(TextId::GuiPreviewNamePrefix)) + data->name).c_str());
        SetWindowTextW(preview_type_, (std::wstring(Text(TextId::GuiPreviewTypePrefix)) + data->type).c_str());
        SetWindowTextW(preview_size_, (std::wstring(Text(TextId::GuiPreviewSizePrefix)) + data->size).c_str());
        SetWindowTextW(preview_location_, (std::wstring(Text(TextId::GuiPreviewLocationPrefix)) + data->location).c_str());
        SetWindowTextW(preview_created_, (std::wstring(Text(TextId::GuiPreviewCreatedPrefix)) + data->created).c_str());
        SetWindowTextW(preview_modified_, (std::wstring(Text(TextId::GuiPreviewModifiedPrefix)) + data->modified).c_str());
        SetPreviewBitmap(data->bitmap);
        data->bitmap = nullptr;
    }

    void UpdatePreviewFromSelection() {
        if (preview_pane_ == nullptr || !preview_visible_) {
            StopPreviewWorker();
            preview_selection_key_.reset();
            preview_request_width_ = 0;
            return;
        }
        const int selected = ListView_GetNextItem(results_, -1, LVNI_SELECTED);
        if (selected < 0 || static_cast<std::size_t>(selected) >= result_display_rows_.size()) {
            StopPreviewWorker();
            ClearPreview();
            return;
        }
        const ResultDisplayRow& row = result_display_rows_[static_cast<std::size_t>(selected)];
        if (row.group_index >= result_groups_.size() || !result_groups_[row.group_index] ||
            result_groups_[row.group_index]->files.empty()) {
            StopPreviewWorker();
            ClearPreview();
            return;
        }
        const DuplicateGroup& group = *result_groups_[row.group_index];
        const std::size_t file_index = row.kind == ResultRowKind::File ? row.file_index : 0U;
        if (file_index >= group.files.size()) {
            StopPreviewWorker();
            ClearPreview();
            return;
        }
        const FileMetadata file = group.files[file_index];
        const UINT dpi = GetDpiForWindow(hwnd_);
        const int thumbnail_side = preview_thumbnail_request_width_ > 0
            ? preview_thumbnail_request_width_
            : ScaleForDpi(300, dpi);
        const PreviewSelectionKey selection_key{group.id, file.path};
        if (preview_selection_key_.has_value() && preview_selection_key_.value() == selection_key &&
            preview_request_width_ == thumbnail_side) {
            // Result rows are virtual and are rebuilt as groups arrive. Keep
            // the existing preview when the selected file is still the same;
            // otherwise a fast scan would restart thumbnail extraction for
            // every newly published group.
            return;
        }
        StopPreviewWorker();
        const std::uint64_t generation = preview_generation_;
        preview_selection_key_ = selection_key;
        preview_request_width_ = thumbnail_side;
        SetPreviewBitmap(nullptr);
        SetWindowTextW(preview_name_, Text(TextId::GuiPreviewNameLoading));
        SetWindowTextW(preview_type_, Text(TextId::GuiPreviewTypePrefix));
        SetWindowTextW(preview_size_, Text(TextId::GuiPreviewSizePrefix));
        SetWindowTextW(preview_location_, Text(TextId::GuiPreviewLocationPrefix));
        SetWindowTextW(preview_created_, Text(TextId::GuiPreviewCreatedPrefix));
        SetWindowTextW(preview_modified_, Text(TextId::GuiPreviewModifiedPrefix));
        preview_worker_ = std::jthread([this, file, generation, thumbnail_side](const std::stop_token stop_token) {
            if (stop_token.stop_requested()) {
                return;
            }
            std::unique_ptr<PreviewData> data =
                BuildPreviewData(file, generation, thumbnail_side);
            if (stop_token.stop_requested()) {
                if (data->bitmap != nullptr) {
                    DeleteObject(data->bitmap);
                }
                return;
            }
            PreviewData* raw = data.release();
            if (PostMessageW(hwnd_, kPreviewReadyMessage, 0, reinterpret_cast<LPARAM>(raw)) == FALSE) {
                if (raw->bitmap != nullptr) {
                    DeleteObject(raw->bitmap);
                }
                delete raw;
            }
        });
    }

    void ShowResultFileContextMenu(const std::filesystem::path& path, const POINT client_point) {
        if (path.empty()) {
            return;
        }

        POINT screen_point = client_point;
        ClientToScreen(results_, &screen_point);
        const HRESULT com_result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const bool uninitialize_com = SUCCEEDED(com_result);
        if (FAILED(com_result) && com_result != RPC_E_CHANGED_MODE) {
            SetStatus(FormatText(TextId::GuiOpenContextMenuInitFailedTemplate, {path.native()}));
            return;
        }

        PIDLIST_ABSOLUTE item_id_list = nullptr;
        IShellFolder* parent_folder = nullptr;
        IContextMenu* context_menu = nullptr;
        HMENU popup_menu = nullptr;
        const auto cleanup = [&] {
            if (context_menu != nullptr) {
                context_menu->Release();
            }
            if (parent_folder != nullptr) {
                parent_folder->Release();
            }
            if (popup_menu != nullptr) {
                DestroyMenu(popup_menu);
            }
            if (item_id_list != nullptr) {
                CoTaskMemFree(item_id_list);
            }
            if (uninitialize_com) {
                CoUninitialize();
            }
        };

        HRESULT result = SHParseDisplayName(path.c_str(), nullptr, &item_id_list, 0, nullptr);
        if (FAILED(result)) {
            cleanup();
            SetStatus(FormatText(TextId::GuiOpenContextMenuObjectFailedTemplate, {path.native()}));
            return;
        }
        PCUITEMID_CHILD child_id = nullptr;
        result = SHBindToParent(item_id_list, IID_PPV_ARGS(&parent_folder), &child_id);
        if (FAILED(result) || parent_folder == nullptr || child_id == nullptr) {
            cleanup();
            SetStatus(FormatText(TextId::GuiLocateParentFailedTemplate, {path.native()}));
            return;
        }
        result = parent_folder->GetUIObjectOf(
            results_,
            1,
            &child_id,
            IID_IContextMenu,
            nullptr,
            reinterpret_cast<void**>(&context_menu));
        if (FAILED(result) || context_menu == nullptr) {
            cleanup();
            SetStatus(FormatText(TextId::GuiContextMenuUnavailableTemplate, {path.native()}));
            return;
        }

        popup_menu = CreatePopupMenu();
        if (popup_menu == nullptr ||
            FAILED(context_menu->QueryContextMenu(popup_menu, 0, 1, kResultContextOpenPath - 1U, CMF_NORMAL))) {
            cleanup();
            SetStatus(FormatText(TextId::GuiContextMenuCreateFailedTemplate, {path.native()}));
            return;
        }
        InsertMenuW(
            popup_menu,
            0,
            MF_BYPOSITION | MF_STRING,
            kResultContextOpenPath,
            Text(TextId::GuiContextMenuOpenPath));
        InsertMenuW(popup_menu, 1, MF_BYPOSITION | MF_SEPARATOR, 0, nullptr);
        const UINT selected_command = TrackPopupMenu(
            popup_menu,
            TPM_RETURNCMD | TPM_RIGHTBUTTON,
            screen_point.x,
            screen_point.y,
            0,
            hwnd_,
            nullptr);
        if (selected_command == kResultContextOpenPath) {
            OpenResultPath(path);
        } else if (selected_command != 0U) {
            CMINVOKECOMMANDINFOEX invoke{};
            invoke.cbSize = sizeof(invoke);
            invoke.fMask = CMIC_MASK_UNICODE;
            invoke.hwnd = hwnd_;
            invoke.lpVerb = MAKEINTRESOURCEA(selected_command - 1U);
            invoke.lpVerbW = MAKEINTRESOURCEW(selected_command - 1U);
            invoke.nShow = SW_SHOWNORMAL;
            context_menu->InvokeCommand(reinterpret_cast<LPCMINVOKECOMMANDINFO>(&invoke));
        }
        cleanup();
    }

    LRESULT HandleNotify(const NMHDR* notification) {
        if (notification == nullptr) {
            return 0;
        }
        const HWND result_header = results_ != nullptr ? ListView_GetHeader(results_) : nullptr;
        if (result_header != nullptr && notification->hwndFrom == result_header) {
            if (notification->code == NM_RCLICK) {
                POINT screen_point{};
                GetCursorPos(&screen_point);
                ShowResultColumnContextMenu(screen_point);
                return 0;
            }
            if (notification->code == HDN_ITEMCLICKW || notification->code == HDN_ITEMCLICKA) {
                const auto* header = reinterpret_cast<const NMHEADERW*>(notification);
                if (header->iItem == 0) {
                    ToggleAllResultFiles();
                }
                return 0;
            }
        }
        if (notification->idFrom != kControlResults) {
            return 0;
        }
        if (notification->code == LVN_ITEMCHANGED) {
            const auto* changed = reinterpret_cast<const NMLISTVIEW*>(notification);
            if ((changed->uChanged & LVIF_STATE) != 0U &&
                ((changed->uOldState ^ changed->uNewState) & LVIS_SELECTED) != 0U) {
                if (!rebuilding_result_rows_) {
                    UpdatePreviewFromSelection();
                }
            }
            UpdateCleanupCommand();
            return 0;
        }
        if (notification->code == NM_CUSTOMDRAW) {
            const auto* custom = reinterpret_cast<const NMLVCUSTOMDRAW*>(notification);
            if (custom->nmcd.dwDrawStage == CDDS_PREPAINT) {
                return CDRF_NOTIFYITEMDRAW;
            }
            if (custom->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                return CDRF_NOTIFYSUBITEMDRAW | CDRF_NOTIFYPOSTPAINT;
            }
            if (custom->nmcd.dwDrawStage == CDDS_ITEMPOSTPAINT &&
                result_state_images_ == nullptr &&
                custom->nmcd.dwItemSpec < result_display_rows_.size()) {
                DrawResultCheckbox(*custom, static_cast<std::size_t>(custom->nmcd.dwItemSpec));
            }
            return 0;
        }
        if (notification->code == NM_CLICK) {
            const auto* activated = reinterpret_cast<const NMITEMACTIVATE*>(notification);
            if (activated->iItem >= 0 && static_cast<std::size_t>(activated->iItem) < result_display_rows_.size()) {
                LVHITTESTINFO hit{};
                hit.pt = activated->ptAction;
                const int hit_item = ListView_SubItemHitTest(results_, &hit);
                if (hit_item == activated->iItem && hit.iSubItem == 0) {
                    const std::size_t row_index = static_cast<std::size_t>(activated->iItem);
                    ToggleResultRowChecked(row_index);
                }
            }
            return 0;
        }
        if (notification->code == NM_KEYDOWN) {
            const auto* key = reinterpret_cast<const NMLVKEYDOWN*>(notification);
            if (key->wVKey == VK_SPACE) {
                const int selected = ListView_GetNextItem(results_, -1, LVNI_SELECTED);
                if (selected >= 0 && static_cast<std::size_t>(selected) < result_display_rows_.size()) {
                    const std::size_t row_index = static_cast<std::size_t>(selected);
                    ToggleResultRowChecked(row_index);
                }
            }
            return 0;
        }
        if (notification->code == NM_RCLICK) {
            const auto* activated = reinterpret_cast<const NMITEMACTIVATE*>(notification);
            if (activated->iItem >= 0 && static_cast<std::size_t>(activated->iItem) < result_display_rows_.size()) {
                const ResultDisplayRow& row = result_display_rows_[static_cast<std::size_t>(activated->iItem)];
                if (row.kind == ResultRowKind::File) {
                    ShowResultFileContextMenu(
                        result_groups_[row.group_index]->files[row.file_index].path,
                        activated->ptAction);
                }
            }
            return 0;
        }
        if (notification->code == NM_DBLCLK) {
            const auto* activated = reinterpret_cast<const NMITEMACTIVATE*>(notification);
            if (activated->iItem >= 0 && static_cast<std::size_t>(activated->iItem) < result_display_rows_.size()) {
                const ResultDisplayRow& row = result_display_rows_[static_cast<std::size_t>(activated->iItem)];
                if (row.kind == ResultRowKind::Group) {
                    result_group_expanded_[row.group_index] = !result_group_expanded_[row.group_index];
                    RebuildResultDisplayRows();
                } else {
                    const std::filesystem::path path = result_groups_[row.group_index]->files[row.file_index].path;
                    LVHITTESTINFO hit{};
                    hit.pt = activated->ptAction;
                    ListView_SubItemHitTest(results_, &hit);
                    if (hit.iItem == activated->iItem && hit.iSubItem == 2) {
                        OpenResultPath(path);
                    } else {
                        OpenResultFile(path);
                    }
                }
            }
            return 0;
        }
        if (notification->code != LVN_GETDISPINFOW) {
            return 0;
        }
        auto* display = reinterpret_cast<NMLVDISPINFOW*>(const_cast<NMHDR*>(notification));
        if (display->item.iItem < 0 ||
            static_cast<std::size_t>(display->item.iItem) >= result_display_rows_.size()) {
            return 0;
        }
        const ResultDisplayRow& row = result_display_rows_[static_cast<std::size_t>(display->item.iItem)];
        const DuplicateGroup& group = *result_groups_[row.group_index];
        display->item.mask |= LVIF_STATE;
        display->item.stateMask = LVIS_STATEIMAGEMASK;
        const ResultCheckState check_state = ResultRowCheckState(static_cast<std::size_t>(display->item.iItem));
        display->item.state = INDEXTOSTATEIMAGEMASK(
            check_state == ResultCheckState::Unchecked
                ? 1
                : check_state == ResultCheckState::Mixed ? 2 : 3);
        if ((display->item.mask & LVIF_TEXT) == 0U) {
            return 0;
        }
        std::wstring text;
        if (row.kind == ResultRowKind::File) {
            const FileMetadata& file = group.files[row.file_index];
            switch (display->item.iSubItem) {
            case 0:
                text = L"";
                break;
            case 1:
                text = L"    " + file.path.filename().native();
                break;
            case 2:
                text = file.path.parent_path().native();
                break;
            case 3:
                text = FormatByteCount(file.size);
                break;
            case 4:
                text = Text(TextId::GuiResultFile);
                break;
            case 5:
                text = L"";
                break;
            case 6:
                text = Text(TextId::GuiResultGroupFiles);
                break;
            default:
                break;
            }
            wcsncpy_s(display->item.pszText, display->item.cchTextMax, text.c_str(), _TRUNCATE);
            return 0;
        }
        switch (display->item.iSubItem) {
        case 0:
            text = L"";
            break;
        case 1:
            text = std::wstring(result_group_expanded_[row.group_index] ? L"▼ " : L"▶ ");
            if (!group.files.empty()) {
                text += group.files.front().path.filename().native();
            }
            break;
        case 2:
            text = GroupDriveSummary(group);
            break;
        case 3:
            text = FormatByteCount(group.file_size);
            break;
        case 4:
            text = std::to_wstring(group.files.size());
            break;
        case 5:
            text = FormatByteCount(group.file_size * static_cast<std::uint64_t>(group.files.size()));
            break;
        case 6:
            switch (group.verification) {
            case DuplicateVerification::SameSizeCandidate:
                text = Text(TextId::GuiResultCandidateMetadata);
                break;
            case DuplicateVerification::SampleHashCandidate:
                text = Text(TextId::GuiResultCandidateSample);
                break;
            case DuplicateVerification::FullBlake3:
                text = Text(TextId::GuiResultConfirmedFull);
                break;
            case DuplicateVerification::ByteForByte:
                text = Text(TextId::GuiResultConfirmedByte);
                break;
            }
            break;
        default:
            break;
        }
        wcsncpy_s(display->item.pszText, display->item.cchTextMax, text.c_str(), _TRUNCATE);
        return 0;
    }

    [[nodiscard]] std::optional<ResultSelectionKey> CurrentResultSelectionKey() const {
        if (results_ == nullptr) {
            return std::nullopt;
        }
        const int selected = ListView_GetNextItem(results_, -1, LVNI_SELECTED);
        if (selected < 0 || static_cast<std::size_t>(selected) >= result_display_rows_.size()) {
            return std::nullopt;
        }
        const ResultDisplayRow& row = result_display_rows_[static_cast<std::size_t>(selected)];
        if (row.group_index >= result_groups_.size() || !result_groups_[row.group_index]) {
            return std::nullopt;
        }
        const DuplicateGroup& group = *result_groups_[row.group_index];
        if (row.kind == ResultRowKind::File) {
            if (row.file_index >= group.files.size()) {
                return std::nullopt;
            }
            return ResultSelectionKey{group.id, row.kind, group.files[row.file_index].path};
        }
        if (group.files.empty()) {
            return std::nullopt;
        }
        return ResultSelectionKey{group.id, row.kind, group.files.front().path};
    }

    [[nodiscard]] std::optional<std::size_t> FindResultRow(
        const std::optional<ResultSelectionKey>& key) const {
        if (!key.has_value()) {
            return std::nullopt;
        }
        for (std::size_t row_index = 0U; row_index < result_display_rows_.size(); ++row_index) {
            const ResultDisplayRow& row = result_display_rows_[row_index];
            if (row.group_index >= result_groups_.size() || !result_groups_[row.group_index]) {
                continue;
            }
            const DuplicateGroup& group = *result_groups_[row.group_index];
            if (group.id != key->group_id || row.kind != key->kind) {
                continue;
            }
            if (row.kind == ResultRowKind::Group) {
                if (!group.files.empty() && group.files.front().path == key->path) {
                    return row_index;
                }
            } else if (row.file_index < group.files.size() && group.files[row.file_index].path == key->path) {
                return row_index;
            }
        }
        return std::nullopt;
    }

    void RebuildResultDisplayRows() {
        const std::optional<ResultSelectionKey> previous_selection = CurrentResultSelectionKey();
        const std::size_t previous_row_count = result_display_rows_.size();
        const std::size_t previous_group_count = result_groups_.size();
        rebuilding_result_rows_ = true;
        result_display_rows_.clear();
        for (std::size_t group_index = 0U; group_index < result_groups_.size(); ++group_index) {
            result_display_rows_.push_back({ResultRowKind::Group, group_index, 0U});
            if (group_index >= result_group_expanded_.size() || !result_group_expanded_[group_index]) {
                continue;
            }
            const DuplicateGroup& group = *result_groups_[group_index];
            for (std::size_t file_index = 0U; file_index < group.files.size(); ++file_index) {
                result_display_rows_.push_back({ResultRowKind::File, group_index, file_index});
            }
        }
        const int item_count = static_cast<int>((std::min)(
            result_display_rows_.size(),
            static_cast<std::size_t>((std::numeric_limits<int>::max)())));
        ListView_SetItemCountEx(results_, item_count, LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
        ApplyResultCheckStates();
        if (const std::optional<std::size_t> restored_row = FindResultRow(previous_selection);
            restored_row.has_value()) {
            ListView_SetItemState(
                results_,
                static_cast<int>(*restored_row),
                LVIS_SELECTED | LVIS_FOCUSED,
                LVIS_SELECTED | LVIS_FOCUSED);
        }
        if (previous_row_count > 0U && result_groups_.size() > previous_group_count &&
            item_count >= static_cast<int>(previous_row_count)) {
            RECT appended_rows{};
            if (ListView_GetItemRect(
                    results_,
                    static_cast<int>(previous_row_count),
                    &appended_rows,
                    LVIR_BOUNDS) != FALSE) {
                RECT client{};
                GetClientRect(results_, &client);
                appended_rows.bottom = client.bottom;
                InvalidateRect(results_, &appended_rows, FALSE);
            } else {
                InvalidateRect(results_, nullptr, FALSE);
            }
        } else {
            InvalidateRect(results_, nullptr, FALSE);
        }
        rebuilding_result_rows_ = false;
        UpdatePreviewFromSelection();
    }

    [[nodiscard]] std::size_t RetainedFileIndex(const std::size_t group_index) const {
        const DuplicateGroup& group = *result_groups_[group_index];
        return static_cast<std::size_t>(std::min_element(
            group.files.begin(),
            group.files.end(),
            [](const FileMetadata& left, const FileMetadata& right) { return left.path.native() < right.path.native(); }) -
            group.files.begin());
    }

    [[nodiscard]] ResultCheckState ResultRowCheckState(const std::size_t row_index) const {
        if (row_index >= result_display_rows_.size()) {
            return ResultCheckState::Unchecked;
        }
        const ResultDisplayRow& row = result_display_rows_[row_index];
        const std::vector<bool>& checked = result_file_checked_[row.group_index];
        if (row.kind == ResultRowKind::File) {
            return row.file_index < checked.size() && checked[row.file_index]
                ? ResultCheckState::Checked
                : ResultCheckState::Unchecked;
        }
        const std::size_t checked_count = static_cast<std::size_t>(std::count(checked.begin(), checked.end(), true));
        if (checked_count == 0U) {
            return ResultCheckState::Unchecked;
        }
        return checked_count == checked.size() ? ResultCheckState::Checked : ResultCheckState::Mixed;
    }

    [[nodiscard]] ResultCheckState ResultHeaderCheckState() const {
        if (result_groups_.empty()) {
            return ResultCheckState::Unchecked;
        }
        std::size_t selected_groups{};
        for (const std::vector<bool>& checked : result_file_checked_) {
            if (std::any_of(checked.begin(), checked.end(), [](const bool value) { return value; })) {
                ++selected_groups;
            }
        }
        if (selected_groups == 0U) {
            return ResultCheckState::Unchecked;
        }
        return selected_groups == result_groups_.size() ? ResultCheckState::Checked : ResultCheckState::Mixed;
    }

    void ToggleAllResultFiles() {
        const bool select = ResultHeaderCheckState() != ResultCheckState::Checked;
        for (std::size_t group_index = 0U; group_index < result_groups_.size(); ++group_index) {
            if (group_index >= result_file_checked_.size() || !result_groups_[group_index]) {
                continue;
            }
            std::vector<bool>& checked = result_file_checked_[group_index];
            std::fill(checked.begin(), checked.end(), select);
            if (select && !checked.empty()) {
                checked[RetainedFileIndex(group_index)] = false;
            }
        }
        ApplyResultCheckStates();
        UpdateCleanupCommand();
    }

    [[nodiscard]] bool IsResultRowChecked(const std::size_t row_index) const {
        return ResultRowCheckState(row_index) == ResultCheckState::Checked;
    }

    void DrawResultCheckbox(const NMLVCUSTOMDRAW& custom, const std::size_t row_index) const {
        const ResultCheckState check_state = ResultRowCheckState(row_index);
        const UINT dpi = GetDpiForWindow(hwnd_);
        const int side = ResultCheckboxSide(dpi);
        const int state = check_state == ResultCheckState::Unchecked
            ? CBS_UNCHECKEDNORMAL
            : check_state == ResultCheckState::Mixed ? CBS_MIXEDNORMAL : CBS_CHECKEDNORMAL;
        HTHEME theme = OpenThemeData(results_, L"Button");
        RECT cell = custom.nmcd.rc;
        if (!ListView_GetSubItemRect(
            results_,
            static_cast<int>(row_index),
            0,
            LVIR_BOUNDS,
            &cell)) {
            return;
        }
        if (side <= 2 || cell.right - cell.left < side || cell.bottom - cell.top < side) {
            if (theme != nullptr) {
                CloseThemeData(theme);
            }
            return;
        }
        RECT box{
            cell.left + ResultCheckboxLeftInset(dpi),
            cell.top + ((cell.bottom - cell.top) - side) / 2,
            cell.left + ResultCheckboxLeftInset(dpi) + side,
            cell.top + ((cell.bottom - cell.top) - side) / 2 + side};
        if (box.right > cell.right) {
            box.left = cell.right - side;
            box.right = cell.right;
        }
        if (theme != nullptr) {
            const HRESULT draw_result =
                DrawThemeBackground(theme, custom.nmcd.hdc, BP_CHECKBOX, state, &box, nullptr);
            CloseThemeData(theme);
            if (SUCCEEDED(draw_result)) {
                return;
            }
        }
        UINT frame_state = check_state == ResultCheckState::Mixed ? DFCS_BUTTON3STATE : DFCS_BUTTONCHECK;
        if (check_state == ResultCheckState::Checked) {
            frame_state |= DFCS_CHECKED;
        }
        DrawFrameControl(custom.nmcd.hdc, &box, DFC_BUTTON, frame_state);
    }

    void DrawResultHeaderCheckbox(const HDC hdc, const RECT& item_rect) const {
        if (hdc == nullptr) {
            return;
        }
        const UINT dpi = GetDpiForWindow(hwnd_);
        const int side = ResultCheckboxSide(dpi);
        const int width = item_rect.right - item_rect.left;
        const int height = item_rect.bottom - item_rect.top;
        if (side <= 2 || width < side || height < side) {
            return;
        }
        const int left = item_rect.left + ResultCheckboxLeftInset(dpi);
        const int top = item_rect.top + (height - side) / 2;
        const ResultCheckState check_state = ResultHeaderCheckState();
        const int state = check_state == ResultCheckState::Unchecked
            ? CBS_UNCHECKEDNORMAL
            : check_state == ResultCheckState::Mixed ? CBS_MIXEDNORMAL : CBS_CHECKEDNORMAL;
        HTHEME theme = OpenThemeData(results_, L"Button");
        RECT box{left, top, left + side, top + side};
        if (theme != nullptr) {
            const HRESULT draw_result = DrawThemeBackground(theme, hdc, BP_CHECKBOX, state, &box, nullptr);
            CloseThemeData(theme);
            if (SUCCEEDED(draw_result)) {
                return;
            }
        }
        UINT frame_state = check_state == ResultCheckState::Mixed ? DFCS_BUTTON3STATE : DFCS_BUTTONCHECK;
        if (check_state == ResultCheckState::Checked) {
            frame_state |= DFCS_CHECKED;
        }
        DrawFrameControl(hdc, &box, DFC_BUTTON, frame_state);
    }

    static LRESULT CALLBACK ResultHeaderSubclassProcedure(
        const HWND header,
        const UINT message,
        const WPARAM w_param,
        const LPARAM l_param,
        const UINT_PTR subclass_id,
        const DWORD_PTR reference_data) {
        const LRESULT result = DefSubclassProc(header, message, w_param, l_param);
        auto* self = reinterpret_cast<MainWindow*>(reference_data);
        if (self == nullptr || (message != WM_PAINT && message != WM_PRINTCLIENT)) {
            return result;
        }
        HDC device_context = nullptr;
        bool release_device_context = false;
        if (message == WM_PRINTCLIENT) {
            device_context = reinterpret_cast<HDC>(w_param);
        } else {
            device_context = GetDC(header);
            release_device_context = true;
        }
        RECT item_rect{};
        if (device_context != nullptr && Header_GetItemRect(header, 0, &item_rect) != FALSE) {
            self->DrawResultHeaderCheckbox(device_context, item_rect);
        }
        if (release_device_context) {
            ReleaseDC(header, device_context);
        }
        return result;
    }

    void ApplyResultCheckStates() {
        if (results_ == nullptr) {
            return;
        }
        InvalidateRect(results_, nullptr, FALSE);
        const ResultCheckState header_state = ResultHeaderCheckState();
        if (!rendered_result_header_state_.has_value() ||
            *rendered_result_header_state_ != header_state) {
            rendered_result_header_state_ = header_state;
            if (const HWND header = ListView_GetHeader(results_); header != nullptr) {
                InvalidateRect(header, nullptr, FALSE);
            }
        }
    }

    void SetResultRowChecked(const std::size_t row_index, const bool checked) {
        const ResultDisplayRow& row = result_display_rows_[row_index];
        std::vector<bool>& group_checked = result_file_checked_[row.group_index];
        if (row.kind == ResultRowKind::Group) {
            std::fill(group_checked.begin(), group_checked.end(), checked);
            if (checked) {
                group_checked[RetainedFileIndex(row.group_index)] = false;
            }
        } else if (checked) {
            const std::size_t checked_count = static_cast<std::size_t>(std::count(group_checked.begin(), group_checked.end(), true));
            if (checked_count + 1U >= group_checked.size()) {
                SetStatus(Text(TextId::GuiSelectionConstraint));
                ApplyResultCheckStates();
                UpdateCleanupCommand();
                return;
            }
            group_checked[row.file_index] = true;
        } else {
            group_checked[row.file_index] = false;
        }
        ApplyResultCheckStates();
        UpdateCleanupCommand();
    }

    void ToggleResultRowChecked(const std::size_t row_index) {
        if (row_index >= result_display_rows_.size()) {
            return;
        }
        const ResultDisplayRow& row = result_display_rows_[row_index];
        if (row.kind == ResultRowKind::Group) {
            const std::vector<bool>& group_checked = result_file_checked_[row.group_index];
            const bool any_checked = std::any_of(
                group_checked.begin(),
                group_checked.end(),
                [](const bool value) { return value; });
            SetResultRowChecked(row_index, !any_checked);
            return;
        }
        SetResultRowChecked(row_index, !IsResultRowChecked(row_index));
    }

    [[nodiscard]] bool HasCheckedResultFiles() const {
        return std::any_of(
            result_file_checked_.begin(),
            result_file_checked_.end(),
            [](const std::vector<bool>& checked) {
                return std::any_of(checked.begin(), checked.end(), [](const bool value) { return value; });
            });
    }

    void UpdateCleanupCommand() const {
        UpdateSelectedCleanupMetric();
        UpdateStatusBar();
        HMENU menu = GetMenu(hwnd_);
        if (menu == nullptr) {
            return;
        }
        const bool enabled = !cleanup_active_ &&
                             (cleanup_selection_window_ == nullptr ||
                              IsWindow(cleanup_selection_window_) == FALSE) &&
                             HasCheckedResultFiles();
        EnableMenuItem(
            menu,
            kCommandCleanupCheckedFiles,
            MF_BYCOMMAND | (enabled ? MF_ENABLED : MF_GRAYED));
        DrawMenuBar(hwnd_);
    }

    void ShowCleanupSelection() {
        if (cleanup_active_) {
            SetStatus(Text(TextId::GuiCleanupAlreadyRunningStatus));
            return;
        }
        if (cleanup_selection_window_ != nullptr && IsWindow(cleanup_selection_window_) != FALSE) {
            SetForegroundWindow(cleanup_selection_window_);
            return;
        }
        std::deque<CleanupPlan> plans;
        std::size_t target_count{};
        for (std::size_t group_index = 0U; group_index < result_groups_.size(); ++group_index) {
            const std::vector<bool>& checked = result_file_checked_[group_index];
            const std::size_t checked_count = static_cast<std::size_t>(std::count(checked.begin(), checked.end(), true));
            if (checked_count == 0U) {
                continue;
            }
            CleanupPlan plan{};
            plan.group = result_groups_[group_index];
            const auto retained_it = std::find(checked.begin(), checked.end(), false);
            if (retained_it == checked.end()) {
                continue;
            }
            plan.retained_index = static_cast<std::size_t>(retained_it - checked.begin());
            for (std::size_t file_index = 0U; file_index < checked.size(); ++file_index) {
                if (checked[file_index]) {
                    plan.target_indices.push_back(file_index);
                }
            }
            target_count += plan.target_indices.size();
            plans.push_back(std::move(plan));
        }
        if (plans.empty()) {
            MessageBoxW(
                hwnd_,
                Text(TextId::GuiBatchNoSelection),
                Text(TextId::AppTitle),
                MB_OK | MB_ICONINFORMATION);
            return;
        }
        const std::wstring confirmation = FormatText(
            TextId::GuiBatchConfirmationTemplate,
            {std::to_wstring(target_count)});
        if (MessageBoxW(
                hwnd_,
                confirmation.c_str(),
                Text(TextId::GuiBatchConfirmationTitle),
                MB_OKCANCEL | MB_ICONWARNING) != IDOK) {
            return;
        }
        CleanupPlan first = std::move(plans.front());
        plans.pop_front();
        queued_cleanup_plans_ = std::move(plans);
        StartCleanup(std::move(first));
        UpdateCleanupCommand();
    }

    void ShowCleanupHistory() {
        if (cleanup_results_window_ != nullptr && IsWindow(cleanup_results_window_) != FALSE) {
            SetForegroundWindow(cleanup_results_window_);
            return;
        }
        cleanup_results_window_ = nullptr;
        cleanup_results_ = nullptr;
        auto* history = new CleanupResultsWindow(hwnd_, cleanup_history_entries_, cleanup_history_summary_);
        if (!history->Create()) {
            delete history;
            MessageBoxW(
                hwnd_,
                Text(TextId::GuiCleanupResultsCreateFailed),
                Text(TextId::AppTitle),
                MB_OK | MB_ICONERROR);
            return;
        }
        cleanup_results_ = history;
        cleanup_results_window_ = history->window();
    }

    void AppendCleanupHistory(const CleanupEvent& event) {
        if (cleanup_history_entries_.size() == kMaximumCleanupHistoryEntries) {
            cleanup_history_entries_.erase(cleanup_history_entries_.begin());
        }
        cleanup_history_entries_.push_back({
            event.path,
            event.logical_size,
            event.result,
            event.physical_estimate_complete,
            event.selected_estimated_reclaim_before_bytes,
            event.selected_estimated_reclaim_after_bytes});
        if (cleanup_results_ != nullptr) {
            cleanup_results_->Append(cleanup_history_entries_.back());
        }
    }

    void UpdateCleanupHistorySummary(std::wstring summary) {
        cleanup_history_summary_ = std::move(summary);
        if (cleanup_results_ != nullptr) {
            cleanup_results_->UpdateSummary(cleanup_history_summary_);
        }
    }

    void StartCleanup(CleanupPlan plan) {
        if (cleanup_active_) {
            MessageBoxW(
                hwnd_,
                Text(TextId::GuiCleanupAlreadyRunning),
                Text(TextId::AppTitle),
                MB_OK | MB_ICONINFORMATION);
            return;
        }
        if (!plan.group || plan.group->files.size() < 2U || plan.target_indices.empty() ||
            plan.retained_index >= plan.group->files.size()) {
            MessageBoxW(
                hwnd_,
                Text(TextId::GuiCleanupPlanIncomplete),
                Text(TextId::AppTitle),
                MB_OK | MB_ICONERROR);
            return;
        }
        if (cleanup_worker_.joinable()) {
            cleanup_worker_.join();
        }

        std::vector<CleanupWorkItem> work_items;
        work_items.reserve(plan.target_indices.size());
        selected_reclaimable_bytes_by_volume_.clear();
        for (const std::size_t target_index : plan.target_indices) {
            const std::optional<RecycleBinCleanupItem> item = HasContentRevalidation(*plan.group)
                ? MakeRecycleBinCleanupItem(*plan.group, target_index, plan.retained_index)
                : MakeUserSelectedRecycleBinCleanupItem(*plan.group, target_index, plan.retained_index);
            if (!item.has_value()) {
                selected_reclaimable_bytes_by_volume_.clear();
                MessageBoxW(
                    hwnd_,
                    Text(TextId::GuiCleanupPlanFailed),
                    Text(TextId::AppTitle),
                    MB_OK | MB_ICONERROR);
                return;
            }
            const FileMetadata& file = plan.group->files[target_index];
            work_items.push_back({
                plan.group->id,
                file.path,
                file.size,
                plan.group->verified_at,
                plan.group,
                target_index,
                *item});
        }
        if (work_items.empty()) {
            selected_reclaimable_bytes_by_volume_.clear();
            return;
        }

        const PhysicalSpaceEstimate selected_estimate =
            EstimateSelectedReclaimableSpace(*plan.group, plan.target_indices);
        if (selected_estimate.complete) {
            for (const auto& [volume_serial, bytes] : selected_estimate.reclaimable_bytes_by_volume) {
                std::wstring volume = FormatText(TextId::GuiVolumeTemplate, {std::to_wstring(volume_serial)});
                for (const std::size_t target_index : plan.target_indices) {
                    if (plan.group->verified_identities[target_index].volume_serial == volume_serial) {
                        const std::wstring root = plan.group->files[target_index].path.root_path().native();
                        if (!root.empty()) {
                            volume = root;
                        }
                        break;
                    }
                }
                selected_reclaimable_bytes_by_volume_[volume] = bytes;
            }
        }

        std::uint64_t selected_total{};
        for (const auto& [volume, bytes] : selected_reclaimable_bytes_by_volume_) {
            static_cast<void>(volume);
            selected_total = SaturatingAdd(selected_total, bytes);
        }
        PreparePendingCleanupEvents();
        cleanup_active_ = true;
        cleanup_session_id_ = L"gui-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                              std::to_wstring(GetTickCount64());
        UpdateSelectedCleanupMetric();
        UpdateCleanupCommand();
        SetStatus(FormatText(TextId::GuiCleanupStartingTemplate, {std::to_wstring(work_items.size())}));
        UpdateCleanupHistorySummary(
            FormatText(TextId::GuiCleanupRunningTemplate, {std::to_wstring(work_items.size())}));

        cleanup_worker_ = std::jthread(
            [this,
             work_items = std::move(work_items),
             session_id = cleanup_session_id_,
             selected_total](const std::stop_token stop_token) mutable {
                const RecycleBinAuditPathResult audit_path = GetDefaultRecycleBinAuditLogPath();
                std::size_t completed{};
                std::uint64_t remaining = selected_total;
                std::vector<std::size_t> pending_indices;
                pending_indices.reserve(work_items.size());
                for (const CleanupWorkItem& work : work_items) {
                    pending_indices.push_back(work.target_index);
                }
                for (CleanupWorkItem& work : work_items) {
                    const PhysicalSpaceTransition transition = work.group
                        ? EstimateSelectedReclaimableTransition(*work.group, pending_indices, work.target_index)
                        : PhysicalSpaceTransition{};
                    const bool physical_estimate_complete =
                        transition.before.complete && transition.after.complete;
                    if (transition.before.complete) {
                        remaining = transition.before.reclaimable_bytes;
                    }
                    const std::uint64_t estimated_before = remaining;
                    const std::uint64_t estimated_after = transition.after.complete
                        ? transition.after.reclaimable_bytes
                        : estimated_before;
                    RecycleBinCleanupResult result{};
                    if (!audit_path.succeeded) {
                        result.status = RecycleBinCleanupStatus::AuditFailure;
                        result.shell_error = audit_path.error;
                        result.message = audit_path.message.empty()
                            ? Text(TextId::GuiCleanupAuditPrepareFailed)
                            : audit_path.message;
                    } else {
                        RecycleBinAuditContext audit_context{};
                        audit_context.session_id = session_id;
                        audit_context.verified_at = work.verified_at;
                        audit_context.selected_estimated_reclaim_before_bytes = estimated_before;
                        audit_context.selected_estimated_reclaim_after_bytes = estimated_after;
                        result = ExecuteRecycleBinCleanup(
                            work.item,
                            audit_path.path,
                            audit_context,
                            stop_token);
                    }
                    ++completed;
                    CleanupEvent event{};
                    event.group_id = work.group_id;
                    event.path = work.path;
                    event.logical_size = work.logical_size;
                    event.result = std::move(result);
                    event.completed_count = completed;
                    event.total_count = work_items.size();
                    event.physical_estimate_complete = physical_estimate_complete;
                    event.selected_estimated_reclaim_before_bytes = estimated_before;
                    event.selected_estimated_reclaim_after_bytes = estimated_after;
                    const bool recycled = event.result.Recycled();
                    QueueCleanupEvent(std::move(event));
                    if (recycled) {
                        const auto pending_it = std::find(
                            pending_indices.begin(), pending_indices.end(), work.target_index);
                        if (pending_it != pending_indices.end()) {
                            pending_indices.erase(pending_it);
                        }
                        remaining = estimated_after;
                    }
                    if (stop_token.stop_requested()) {
                        break;
                    }
                }
                CleanupEvent completed_event{};
                completed_event.completed = true;
                completed_event.completed_count = completed;
                completed_event.total_count = work_items.size();
                QueueCleanupEvent(std::move(completed_event));
            });
    }

    void QueueCleanupEvent(CleanupEvent event) {
        bool post_drain_message{};
        {
            std::unique_lock lock(pending_cleanup_events_mutex_);
            if (!accept_cleanup_events_) {
                return;
            }
            pending_cleanup_event_space_.wait(lock, [this] {
                return pending_cleanup_events_.size() < kMaximumPendingCleanupEvents || !accept_cleanup_events_;
            });
            if (!accept_cleanup_events_) {
                return;
            }
            pending_cleanup_events_.push_back(std::move(event));
            if (!cleanup_event_drain_scheduled_) {
                cleanup_event_drain_scheduled_ = true;
                post_drain_message = true;
            }
        }
        if (post_drain_message && PostMessageW(hwnd_, kCleanupEventMessage, 0, 0) == FALSE) {
            std::scoped_lock lock(pending_cleanup_events_mutex_);
            accept_cleanup_events_ = false;
            cleanup_event_drain_scheduled_ = false;
            pending_cleanup_events_.clear();
            pending_cleanup_event_space_.notify_all();
        }
    }

    void DrainPendingCleanupEvents() {
        std::deque<CleanupEvent> events;
        {
            std::scoped_lock lock(pending_cleanup_events_mutex_);
            const std::size_t count = (std::min)(kCleanupEventDrainBatchSize, pending_cleanup_events_.size());
            for (std::size_t index = 0U; index < count; ++index) {
                events.push_back(std::move(pending_cleanup_events_.front()));
                pending_cleanup_events_.pop_front();
            }
            if (pending_cleanup_events_.empty()) {
                cleanup_event_drain_scheduled_ = false;
            }
            pending_cleanup_event_space_.notify_all();
        }
        for (const CleanupEvent& event : events) {
            HandleCleanupEvent(event);
        }
        bool drain_again{};
        {
            std::scoped_lock lock(pending_cleanup_events_mutex_);
            drain_again = !pending_cleanup_events_.empty();
        }
        if (drain_again) {
            SetTimer(hwnd_, kCleanupEventDrainTimer, 10U, nullptr);
        }
    }

    void PreparePendingCleanupEvents() {
        KillTimer(hwnd_, kCleanupEventDrainTimer);
        std::scoped_lock lock(pending_cleanup_events_mutex_);
        pending_cleanup_events_.clear();
        accept_cleanup_events_ = true;
        cleanup_event_drain_scheduled_ = false;
        pending_cleanup_event_space_.notify_all();
    }

    void HandleCleanupEvent(const CleanupEvent& event) {
        if (event.completed) {
            cleanup_active_ = false;
            if (cleanup_worker_.joinable()) {
                cleanup_worker_.join();
            }
            SetStatus(FormatText(
                TextId::GuiCleanupFinishedAuditTemplate,
                {std::to_wstring(event.completed_count), std::to_wstring(event.total_count)}));
            UpdateCleanupHistorySummary(
                FormatText(
                    TextId::GuiCleanupFinishedTemplate,
                    {std::to_wstring(event.completed_count), std::to_wstring(event.total_count)}));
            selected_reclaimable_bytes_by_volume_.clear();
            if (!queued_cleanup_plans_.empty()) {
                CleanupPlan next = std::move(queued_cleanup_plans_.front());
                queued_cleanup_plans_.pop_front();
                StartCleanup(std::move(next));
                return;
            }
            UpdateSelectedCleanupMetric();
            UpdateCleanupCommand();
            return;
        }
        if (event.result.Recycled()) {
            RemoveRecycledPathFromResults(event.group_id, event.path);
            SetStatus(FormatText(
                TextId::GuiCleanupItemMovedTemplate,
                {std::to_wstring(event.completed_count),
                 std::to_wstring(event.total_count),
                 event.path.native()}));
        } else {
            const std::wstring message = event.result.message.empty()
                ? Text(TextId::GuiCleanupItemIncomplete)
                : event.result.message;
            SetStatus(FormatText(
                TextId::GuiCleanupItemFailedTemplate,
                {std::to_wstring(event.completed_count),
                 std::to_wstring(event.total_count),
                 event.path.native(),
                 message}));
        }
        AppendCleanupHistory(event);
        UpdateCleanupHistorySummary(FormatText(
            TextId::GuiCleanupRunningUpdateTemplate,
            {std::to_wstring(event.completed_count), std::to_wstring(event.total_count)}));
        UpdateSelectedCleanupMetric();
        UpdateCleanupCommand();
    }

    void RemoveRecycledPathFromResults(
        const std::uint64_t group_id,
        const std::filesystem::path& path) {
        for (std::size_t group_index = 0U; group_index < result_groups_.size(); ++group_index) {
            const std::shared_ptr<const DuplicateGroup>& original = result_groups_[group_index];
            if (!original || original->id != group_id) {
                continue;
            }
            const auto file_it = std::find_if(
                original->files.begin(),
                original->files.end(),
                [&path](const FileMetadata& file) { return file.path == path; });
            if (file_it == original->files.end()) {
                return;
            }
            const std::size_t file_index = static_cast<std::size_t>(file_it - original->files.begin());
            auto replacement = std::make_shared<DuplicateGroup>(*original);
            replacement->files.erase(replacement->files.begin() + static_cast<std::ptrdiff_t>(file_index));
            if (replacement->verified_identities.size() == original->files.size()) {
                replacement->verified_identities.erase(
                    replacement->verified_identities.begin() + static_cast<std::ptrdiff_t>(file_index));
            }
            if (replacement->files.size() < 2U) {
                result_groups_.erase(result_groups_.begin() + static_cast<std::ptrdiff_t>(group_index));
                result_group_expanded_.erase(result_group_expanded_.begin() + static_cast<std::ptrdiff_t>(group_index));
                result_file_checked_.erase(result_file_checked_.begin() + static_cast<std::ptrdiff_t>(group_index));
            } else {
                result_groups_[group_index] = std::move(replacement);
                result_file_checked_[group_index].erase(
                    result_file_checked_[group_index].begin() + static_cast<std::ptrdiff_t>(file_index));
            }
            RebuildResultDisplayRows();
            return;
        }
    }

    [[nodiscard]] std::uint64_t LogicalDuplicateBytesForDisplayedGroups() const {
        std::uint64_t total{};
        for (const std::shared_ptr<const DuplicateGroup>& group : result_groups_) {
            if (!group) {
                continue;
            }
            total = SaturatingAdd(
                total,
                SaturatingMultiply(group->file_size, static_cast<std::uint64_t>(group->files.size())));
        }
        return total;
    }

    [[nodiscard]] std::size_t LogicalDuplicatePathCountForDisplayedGroups() const {
        std::size_t total{};
        for (const std::shared_ptr<const DuplicateGroup>& group : result_groups_) {
            if (!group || group->files.size() > (std::numeric_limits<std::size_t>::max)() - total) {
                return (std::numeric_limits<std::size_t>::max)();
            }
            total += group->files.size();
        }
        return total;
    }

    [[nodiscard]] ResultTotals DisplayedResultTotals() const {
        ResultTotals totals{};
        for (const std::shared_ptr<const DuplicateGroup>& group : result_groups_) {
            if (!group) {
                continue;
            }
            if (totals.groups != (std::numeric_limits<std::size_t>::max)()) {
                ++totals.groups;
            }
            for (const FileMetadata& file : group->files) {
                totals.bytes = SaturatingAdd(totals.bytes, file.size);
                if (totals.files != (std::numeric_limits<std::size_t>::max)()) {
                    ++totals.files;
                }
            }
        }
        return totals;
    }

    [[nodiscard]] std::size_t SelectedGroupCount() const {
        std::size_t count{};
        for (const std::vector<bool>& checked : result_file_checked_) {
            if (std::any_of(checked.begin(), checked.end(), [](const bool value) { return value; }) &&
                count != (std::numeric_limits<std::size_t>::max)()) {
                ++count;
            }
        }
        return count;
    }

    [[nodiscard]] SelectedFileSummary SelectedFileTotals() const {
        SelectedFileSummary summary{};
        for (std::size_t group_index = 0U; group_index < result_groups_.size(); ++group_index) {
            if (group_index >= result_file_checked_.size() || !result_groups_[group_index]) {
                continue;
            }
            const std::vector<bool>& checked = result_file_checked_[group_index];
            const std::vector<FileMetadata>& files = result_groups_[group_index]->files;
            const std::size_t count = (std::min)(checked.size(), files.size());
            for (std::size_t file_index = 0U; file_index < count; ++file_index) {
                if (!checked[file_index]) {
                    continue;
                }
                summary.bytes = SaturatingAdd(summary.bytes, files[file_index].size);
                if (summary.count != (std::numeric_limits<std::size_t>::max)()) {
                    ++summary.count;
                }
            }
        }
        return summary;
    }

    void UpdateSelectedCleanupMetric() const {
        if (reclaimable_metric_ == nullptr && selected_metric_ == nullptr) {
            return;
        }
        const SelectedFileSummary summary = SelectedFileTotals();
        if (reclaimable_metric_ != nullptr) {
            SetWindowTextW(
                reclaimable_metric_,
                FormatText(TextId::GuiReclaimableMetricTemplate, {FormatByteCount(summary.bytes)}).c_str());
        }
        if (selected_metric_ != nullptr) {
            const std::wstring text = summary.count == 0U
                ? Text(TextId::GuiSelectedMetricNone)
                : FormatText(TextId::GuiSelectedMetricCountTemplate, {std::to_wstring(summary.count)});
            SetWindowTextW(selected_metric_, text.c_str());
        }
    }

    void StopCleanupAndDiscardPendingEvents() {
        KillTimer(hwnd_, kCleanupEventDrainTimer);
        {
            std::scoped_lock lock(pending_cleanup_events_mutex_);
            accept_cleanup_events_ = false;
            cleanup_event_drain_scheduled_ = false;
            pending_cleanup_events_.clear();
            pending_cleanup_event_space_.notify_all();
        }
        if (cleanup_worker_.joinable()) {
            cleanup_worker_.request_stop();
            cleanup_worker_.join();
        }
        queued_cleanup_plans_.clear();
        cleanup_active_ = false;
    }

    void UpdateScopeControls(const bool scan_active = false) {
        const LRESULT selection = SendMessageW(scope_combo_, CB_GETCURSEL, 0, 0);
        const bool specific_folder = selection == 1;
        const bool custom_range = selection == 2;
        if (previous_scope_selection_ == 1 && !specific_folder) {
            single_scope_path_ = Trim(WindowText(scope_path_));
        }
        if (specific_folder && previous_scope_selection_ != 1) {
            SetWindowTextW(scope_path_, single_scope_path_.c_str());
        }
        previous_scope_selection_ = selection;

        ShowWindow(scope_path_, selection == 0 ? SW_HIDE : SW_SHOWNA);
        ShowWindow(browse_button_, specific_folder ? SW_SHOWNA : SW_HIDE);
        ShowWindow(edit_range_button_, custom_range ? SW_SHOWNA : SW_HIDE);
        SetScopePathReadOnly(!specific_folder);
        EnableWindow(
            scope_path_,
            (custom_range || (!scan_active && specific_folder)) ? TRUE : FALSE);
        EnableWindow(browse_button_, !scan_active && specific_folder ? TRUE : FALSE);
        EnableWindow(edit_range_button_, !scan_active && custom_range ? TRUE : FALSE);
        if (custom_range) {
            UpdateCustomRangeSummary();
        }
        LayoutControls();
    }

    void SetScopePathReadOnly(const bool read_only) const {
        const HWND edit = FindWindowExW(scope_path_, nullptr, L"Edit", nullptr);
        if (edit != nullptr) {
            SendMessageW(edit, EM_SETREADONLY, read_only ? TRUE : FALSE, 0);
        }
    }

    void UpdateCustomRangeSummary() const {
        const std::wstring summary = FormatText(
            TextId::GuiScopeCustomSummaryTemplate,
            {std::to_wstring(custom_include_paths_.size()), std::to_wstring(custom_exclude_paths_.size())});
        SetWindowTextW(scope_path_, summary.c_str());
    }

    void EditCustomRange() {
        if (session_ && !IsTerminalState(session_->state())) {
            return;
        }
        if (range_editor_window_ != nullptr && IsWindow(range_editor_window_) != FALSE) {
            SetForegroundWindow(range_editor_window_);
            return;
        }
        range_editor_window_ = nullptr;
        auto* editor = new RangeEditorDialog(hwnd_, custom_include_paths_, custom_exclude_paths_);
        if (!editor->Create()) {
            delete editor;
            MessageBoxW(
                hwnd_,
                Text(TextId::GuiRangeEditorCreateFailed),
                Text(TextId::AppTitle),
                MB_OK | MB_ICONERROR);
            return;
        }
        range_editor_window_ = editor->window();
    }

    void ShowScanDiagnostics() {
        if (scan_diagnostics_window_ != nullptr && IsWindow(scan_diagnostics_window_) != FALSE) {
            SetForegroundWindow(scan_diagnostics_window_);
            return;
        }
        scan_diagnostics_window_ = nullptr;
        scan_diagnostics_ = nullptr;
        auto* diagnostics = new ScanDiagnosticsWindow(hwnd_, displayed_statistics_, diagnostic_errors_);
        if (!diagnostics->Create()) {
            delete diagnostics;
            MessageBoxW(
                hwnd_,
                Text(TextId::GuiDiagnosticsCreateFailed),
                Text(TextId::AppTitle),
                MB_OK | MB_ICONERROR);
            return;
        }
        scan_diagnostics_ = diagnostics;
        scan_diagnostics_window_ = diagnostics->window();
    }

    void AppendDiagnosticError(const std::filesystem::path& path, std::wstring message) {
        if (message.empty()) {
            message = Text(TextId::GuiDiagnosticFallback);
        }
        if (diagnostic_errors_.size() == kMaximumDiagnosticErrors) {
            diagnostic_errors_.erase(diagnostic_errors_.begin());
        }
        diagnostic_errors_.push_back({path, std::move(message)});
        if (scan_diagnostics_ != nullptr) {
            scan_diagnostics_->AppendError(diagnostic_errors_.back());
        }
    }

    void RememberScopePath(const std::wstring& path) {
        if (path.empty()) {
            return;
        }
        LRESULT index = SendMessageW(
            scope_path_,
            CB_FINDSTRINGEXACT,
            static_cast<WPARAM>(-1),
            reinterpret_cast<LPARAM>(path.c_str()));
        if (index == CB_ERR) {
            index = SendMessageW(
                scope_path_,
                CB_INSERTSTRING,
                0,
                reinterpret_cast<LPARAM>(path.c_str()));
        }
        if (index != CB_ERR && index != CB_ERRSPACE) {
            SendMessageW(scope_path_, CB_SETCURSEL, static_cast<WPARAM>(index), 0);
        } else {
            SetWindowTextW(scope_path_, path.c_str());
        }
        single_scope_path_ = WindowText(scope_path_);
    }

    void BrowseForScope() {
        BROWSEINFOW browse{};
        browse.hwndOwner = hwnd_;
        browse.lpszTitle = Text(TextId::GuiBrowseTitle);
        browse.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        PIDLIST_ABSOLUTE item_id_list = SHBrowseForFolderW(&browse);
        if (item_id_list == nullptr) {
            return;
        }
        wchar_t path[MAX_PATH]{};
        if (SHGetPathFromIDListW(item_id_list, path) != FALSE) {
            RememberScopePath(path);
        }
        CoTaskMemFree(item_id_list);
    }

    void StartScan() {
        if (session_ && !IsTerminalState(session_->state())) {
            return;
        }
        const auto minimum_size = ParseMinimumSize(WindowText(minimum_size_combo_));
        if (!minimum_size.has_value()) {
            MessageBoxW(
                hwnd_,
                Text(TextId::GuiMinimumSizeInvalid),
                Text(TextId::AppTitle),
                MB_OK | MB_ICONWARNING);
            return;
        }

        ScanOptions options{};
        options.query.minimum_size_bytes = *minimum_size;
        options.query.scan_order = SendMessageW(scan_order_combo_, CB_GETCURSEL, 0, 0) == 1
            ? ScanOrder::SizeAscending
            : ScanOrder::SizeDescending;
        switch (SendMessageW(verification_combo_, CB_GETCURSEL, 0, 0)) {
        case 0:
            options.verification_mode = VerificationMode::MetadataOnly;
            break;
        case 1:
            options.verification_mode = VerificationMode::SampleHashOnly;
            break;
        case 3:
            options.verification_mode = VerificationMode::ByteForByte;
            break;
        default:
            options.verification_mode = VerificationMode::FullBlake3;
            break;
        }
        options.require_matching_file_names =
            SendMessageW(match_file_name_, BM_GETCHECK, 0, 0) == BST_CHECKED;
        const LRESULT scope_selection = SendMessageW(scope_combo_, CB_GETCURSEL, 0, 0);
        if (scope_selection == 1) {
            const std::wstring scope_path = Trim(WindowText(scope_path_));
            if (scope_path.empty()) {
                MessageBoxW(
                    hwnd_,
                    Text(TextId::GuiChooseIncludeFolder),
                    Text(TextId::AppTitle),
                    MB_OK | MB_ICONWARNING);
                return;
            }
            RememberScopePath(scope_path);
            options.query.include_paths.emplace_back(scope_path);
        } else if (scope_selection == 2) {
            if (custom_include_paths_.empty() && custom_exclude_paths_.empty()) {
                MessageBoxW(
                    hwnd_,
                    Text(TextId::GuiCustomScopeEmpty),
                    Text(TextId::AppTitle),
                    MB_OK | MB_ICONWARNING);
                return;
            }
            options.query.include_paths = custom_include_paths_;
            options.query.exclude_paths = custom_exclude_paths_;
        }

        result_groups_.clear();
        result_group_expanded_.clear();
        result_file_checked_.clear();
        result_display_rows_.clear();
        UpdateCleanupCommand();
        diagnostic_errors_.clear();
        if (scan_diagnostics_ != nullptr) {
            scan_diagnostics_->ResetErrors();
        }
        ListView_SetItemCountEx(results_, 0, LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
        StopPreviewWorker();
        ClearPreview();
        StopSessionAndDiscardPendingEvents();
        PreparePendingScanEvents();
        session_ = std::make_unique<ScanSession>(
            std::move(options),
            [this](const ScanEvent& event) {
                QueueScanEvent(event);
            });
        if (!session_->Start()) {
            SetStatus(Text(TextId::GuiSessionStartFailed));
            StopSessionAndDiscardPendingEvents();
            return;
        }
        SetControlsForState(ScanState::Discovering);
        SetStatus(Text(TextId::GuiConnecting));
        UpdateMetrics(session_->statistics());
    }

    void TogglePause() {
        if (!session_) {
            return;
        }
        if (session_->state() == ScanState::Paused) {
            session_->Resume();
            SetStatus(Text(TextId::GuiResuming));
        } else if (session_->state() == ScanState::Discovering || session_->state() == ScanState::Scanning) {
            session_->RequestPause();
            SetStatus(Text(TextId::GuiPausePending));
        }
    }

    void StopScan() {
        if (session_ && !IsTerminalState(session_->state())) {
            DiscardPendingScanEventsForStop();
            session_->RequestStop();
            SetControlsForState(ScanState::Cancelling);
            SetStatus(Text(TextId::GuiStopping));
        }
    }

    void QueueScanEvent(const ScanEvent& event) {
        bool post_drain_message{};
        {
            std::unique_lock lock(pending_scan_events_mutex_);
            if (!accept_scan_events_) {
                return;
            }
            const bool terminal = event.kind == ScanEventKind::Completed || event.kind == ScanEventKind::Failed;
            if (discard_scan_events_for_stop_ && !terminal) {
                return;
            }
            if (!discard_scan_events_for_stop_) {
                pending_scan_event_space_.wait(lock, [this] {
                    return pending_scan_events_.size() < kMaximumPendingScanEvents || !accept_scan_events_ ||
                           discard_scan_events_for_stop_;
                });
                if (!accept_scan_events_ || discard_scan_events_for_stop_) {
                    return;
                }
            }
            pending_scan_events_.push_back(event);
            if (!scan_event_drain_scheduled_) {
                scan_event_drain_scheduled_ = true;
                post_drain_message = true;
            }
        }
        if (post_drain_message && PostMessageW(hwnd_, kScanEventMessage, 0, 0) == FALSE) {
            std::scoped_lock lock(pending_scan_events_mutex_);
            accept_scan_events_ = false;
            scan_event_drain_scheduled_ = false;
            pending_scan_events_.clear();
            pending_scan_event_space_.notify_all();
        }
    }

    void DrainPendingScanEvents() {
        std::deque<ScanEvent> events;
        {
            std::scoped_lock lock(pending_scan_events_mutex_);
            const std::size_t count = (std::min)(kScanEventDrainBatchSize, pending_scan_events_.size());
            for (std::size_t index = 0U; index < count; ++index) {
                events.push_back(std::move(pending_scan_events_.front()));
                pending_scan_events_.pop_front();
            }
            if (pending_scan_events_.empty()) {
                scan_event_drain_scheduled_ = false;
            }
            pending_scan_event_space_.notify_all();
        }

        for (const ScanEvent& event : events) {
            HandleScanEvent(event);
        }

        bool drain_again{};
        {
            std::scoped_lock lock(pending_scan_events_mutex_);
            drain_again = !pending_scan_events_.empty();
        }
        if (drain_again) {
            SetTimer(hwnd_, kScanEventDrainTimer, 10U, nullptr);
        }
    }

    void PreparePendingScanEvents() {
        KillTimer(hwnd_, kScanEventDrainTimer);
        std::scoped_lock lock(pending_scan_events_mutex_);
        pending_scan_events_.clear();
        accept_scan_events_ = true;
        discard_scan_events_for_stop_ = false;
        scan_event_drain_scheduled_ = false;
        pending_scan_event_space_.notify_all();
    }

    void DiscardPendingScanEventsForStop() {
        std::scoped_lock lock(pending_scan_events_mutex_);
        discard_scan_events_for_stop_ = true;
        pending_scan_events_.clear();
        pending_scan_event_space_.notify_all();
    }

    void HandleScanEvent(const ScanEvent& event) {
        if (event.kind == ScanEventKind::FileError || event.kind == ScanEventKind::Failed) {
            AppendDiagnosticError(event.file_path, event.message);
        }
        UpdateMetrics(event.statistics);
        if (event.duplicate_group) {
            result_groups_.push_back(event.duplicate_group);
            result_group_expanded_.push_back(false);
            result_file_checked_.push_back(std::vector<bool>(event.duplicate_group->files.size(), false));
            RebuildResultDisplayRows();
            UpdateCleanupCommand();
            UpdateMetrics(displayed_statistics_);
        }

        // Keep the left status pane stable while a scan is active.  Per-file
        // progress and newly confirmed groups remain available through the
        // statistics window and result list, rather than flashing several
        // competing messages in the status bar.
        switch (event.state) {
        case ScanState::Discovering:
        case ScanState::Scanning:
            SetStatus(Text(TextId::GuiScanning));
            break;
        case ScanState::Paused:
            SetStatus(Text(TextId::GuiPaused));
            break;
        case ScanState::Cancelling:
            SetStatus(Text(TextId::GuiStopping));
            break;
        case ScanState::Completed:
            SetStatus(Text(TextId::GuiScanCompleted));
            break;
        case ScanState::Cancelled:
            SetStatus(Text(TextId::GuiScanStopped));
            break;
        case ScanState::Failed:
            SetStatus(event.message.empty() ? Text(TextId::GuiScanFailed) : event.message);
            break;
        case ScanState::Created:
            if (!event.message.empty()) {
                SetStatus(event.message);
            }
            break;
        }
        SetControlsForState(event.state);
    }

    void UpdateMetrics(const ScanStatistics& statistics) {
        displayed_statistics_ = statistics;
        if (scan_diagnostics_ != nullptr) {
            scan_diagnostics_->UpdateStatistics(displayed_statistics_);
        }
        const std::uint64_t logical_duplicate_bytes = LogicalDuplicateBytesForDisplayedGroups();
        const std::size_t logical_duplicate_paths = LogicalDuplicatePathCountForDisplayedGroups();
        SetWindowTextW(
            logical_metric_,
            FormatText(
                TextId::GuiLogicalMetricTemplate,
                {FormatByteCount(logical_duplicate_bytes),
                 std::to_wstring(result_groups_.size()),
                 std::to_wstring(logical_duplicate_paths)})
                .c_str());
        UpdateSelectedCleanupMetric();
        UpdateStatusBar();
    }

    void SetControlsForState(const ScanState state) {
        if (controls_state_initialized_ && displayed_control_state_ == state) {
            return;
        }
        displayed_control_state_ = state;
        controls_state_initialized_ = true;
        const bool active = state == ScanState::Discovering || state == ScanState::Scanning ||
                            state == ScanState::Paused || state == ScanState::Cancelling;
        const bool can_pause = state == ScanState::Discovering || state == ScanState::Scanning ||
                               state == ScanState::Paused;
        const bool is_paused = state == ScanState::Paused;
        EnableWindow(scope_combo_, active ? FALSE : TRUE);
        EnableWindow(minimum_size_combo_, active ? FALSE : TRUE);
        EnableWindow(scan_order_combo_, active ? FALSE : TRUE);
        EnableWindow(verification_combo_, active ? FALSE : TRUE);
        EnableWindow(match_file_name_, active ? FALSE : TRUE);
        UpdateScopeControls(active);
        HMENU menu = GetMenu(hwnd_);
        if (menu != nullptr) {
            ModifyMenuW(
                menu,
                kCommandScanPause,
                MF_BYCOMMAND | MF_STRING,
                kCommandScanPause,
                is_paused ? Text(TextId::GuiMenuResume) : Text(TextId::GuiMenuPause));
            EnableMenuItem(menu, kCommandScanStart, MF_BYCOMMAND | (active ? MF_GRAYED : MF_ENABLED));
            EnableMenuItem(menu, kCommandScanPause, MF_BYCOMMAND | (can_pause ? MF_ENABLED : MF_GRAYED));
            EnableMenuItem(menu, kCommandScanStop, MF_BYCOMMAND | (active ? MF_ENABLED : MF_GRAYED));
            DrawMenuBar(hwnd_);
        }
        UpdateCleanupCommand();
    }

    void SetStatus(std::wstring text) {
        status_text_ = std::move(text);
        UpdateStatusBar();
    }

    [[nodiscard]] std::wstring CompactStatusText() const {
        if (status_text_.rfind(Text(TextId::GuiStatusValidatingPrefix), 0U) == 0U ||
            status_text_.rfind(Text(TextId::GuiStatusConnectingPrefix), 0U) == 0U ||
            status_text_.rfind(Text(TextId::GuiStatusResumingPrefix), 0U) == 0U ||
            status_text_.rfind(Text(TextId::GuiStatusPausingPrefix), 0U) == 0U) {
            return Text(TextId::GuiCompactScanning);
        }
        constexpr std::size_t kMaximumStatusCharacters = 42U;
        if (status_text_.size() > kMaximumStatusCharacters) {
            return status_text_.substr(0U, kMaximumStatusCharacters - 1U) + L"…";
        }
        return status_text_;
    }

    [[nodiscard]] int PreviewStatusAreaWidth(const UINT dpi) const {
        return ScaleForDpi(kPreviewStatusAreaWidthAt96Dpi, dpi);
    }

    [[nodiscard]] int StatusGripWidth(const UINT dpi) const {
        return GetSystemMetricsForDpi(SM_CXVSCROLL, dpi) + ScaleForDpi(2, dpi);
    }

    [[nodiscard]] RECT PreviewStatusIconRect() const {
        RECT status_client{};
        if (status_ == nullptr || GetClientRect(status_, &status_client) == FALSE) {
            return {};
        }
        const UINT dpi = GetDpiForWindow(hwnd_);
        const int icon_right = static_cast<int>(status_client.right) - StatusGripWidth(dpi);
        const int icon_left = (std::max)(
            static_cast<int>(status_client.left),
            icon_right - PreviewStatusAreaWidth(dpi));
        return RECT{icon_left, status_client.top, icon_right, status_client.bottom};
    }

    [[nodiscard]] bool IsPreviewStatusPoint(const POINT& point) const {
        const RECT icon_rect = PreviewStatusIconRect();
        return icon_rect.right > icon_rect.left && PtInRect(&icon_rect, point) != FALSE;
    }

    void DrawPreviewStatusIcon(const HDC device_context) const {
        if (device_context == nullptr) {
            return;
        }
        const RECT area = PreviewStatusIconRect();
        if (area.right <= area.left || area.bottom <= area.top) {
            return;
        }
        FillRect(device_context, &area, GetSysColorBrush(COLOR_3DFACE));

        const UINT dpi = GetDpiForWindow(hwnd_);
        const int area_width = area.right - area.left;
        const int area_height = area.bottom - area.top;
        const int icon_width = (std::min)(ScaleForDpi(14, dpi), (std::max)(0, area_width - 8));
        const int icon_height = (std::min)(ScaleForDpi(10, dpi), (std::max)(0, area_height - 6));
        if (icon_width <= 2 || icon_height <= 2) {
            return;
        }
        const int icon_left = area.left + (area_width - icon_width) / 2;
        const int icon_top = area.top + (area_height - icon_height) / 2;
        RECT icon{icon_left, icon_top, icon_left + icon_width, icon_top + icon_height};
        const COLORREF foreground = GetSysColor(COLOR_WINDOWTEXT);
        const COLORREF background = GetSysColor(COLOR_3DFACE);
        // Keep the status icon deliberately quieter than ordinary text while
        // retaining enough contrast for the toggle affordance.
        const COLORREF icon_color = RGB(
            (GetRValue(foreground) * 45 + GetRValue(background) * 55) / 100,
            (GetGValue(foreground) * 45 + GetGValue(background) * 55) / 100,
            (GetBValue(foreground) * 45 + GetBValue(background) * 55) / 100);
        HPEN pen = CreatePen(PS_SOLID, (std::max)(1, ScaleForDpi(1, dpi)), icon_color);
        HGDIOBJ previous_pen = SelectObject(device_context, pen);
        HGDIOBJ previous_brush = SelectObject(device_context, GetStockObject(NULL_BRUSH));
        Rectangle(device_context, icon.left, icon.top, icon.right, icon.bottom);
        const int divider_x = icon.left + (icon_width * 2) / 3;
        MoveToEx(device_context, divider_x, icon.top, nullptr);
        LineTo(device_context, divider_x, icon.bottom);
        SelectObject(device_context, previous_brush);
        SelectObject(device_context, previous_pen);
        DeleteObject(pen);
    }

    static LRESULT CALLBACK StatusBarSubclassProcedure(
        const HWND status,
        const UINT message,
        const WPARAM w_param,
        const LPARAM l_param,
        const UINT_PTR subclass_id,
        const DWORD_PTR reference_data) {
        auto* self = reinterpret_cast<MainWindow*>(reference_data);
        if (self == nullptr) {
            return DefSubclassProc(status, message, w_param, l_param);
        }

        if (message == WM_LBUTTONDOWN || message == WM_LBUTTONUP) {
            const POINT point{
                static_cast<short>(LOWORD(l_param)),
                static_cast<short>(HIWORD(l_param))};
            if (message == WM_LBUTTONDOWN && self->IsPreviewStatusPoint(point)) {
                self->preview_status_pressed_ = true;
                SetCapture(status);
                return 0;
            }
            if (message == WM_LBUTTONUP && self->preview_status_pressed_) {
                const bool activate = self->IsPreviewStatusPoint(point);
                self->preview_status_pressed_ = false;
                if (GetCapture() == status) {
                    ReleaseCapture();
                }
                if (activate) {
                    self->TogglePreviewPane();
                }
                return 0;
            }
        } else if (message == WM_CAPTURECHANGED) {
            self->preview_status_pressed_ = false;
        } else if (message == WM_SETCURSOR) {
            POINT screen_point{};
            GetCursorPos(&screen_point);
            ScreenToClient(status, &screen_point);
            if (self->IsPreviewStatusPoint(screen_point)) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
        }

        const LRESULT result = DefSubclassProc(status, message, w_param, l_param);
        if (message == WM_PAINT) {
            HDC device_context = GetDC(status);
            if (device_context != nullptr) {
                self->DrawPreviewStatusIcon(device_context);
                ReleaseDC(status, device_context);
            }
        } else if (message == WM_PRINT || message == WM_PRINTCLIENT) {
            self->DrawPreviewStatusIcon(reinterpret_cast<HDC>(w_param));
        }
        return result;
    }

    void UpdateStatusBar() const {
        if (status_ == nullptr) {
            return;
        }

        const SelectedFileSummary selected = SelectedFileTotals();
        const ResultTotals totals = DisplayedResultTotals();
        const std::array<std::wstring, 4U> statistic_texts = {{
            Text(TextId::GuiStatusSelected),
            FormatText(TextId::GuiStatusGroupsTemplate, {std::to_wstring(SelectedGroupCount()), std::to_wstring(totals.groups)}),
            FormatText(TextId::GuiStatusFilesTemplate, {std::to_wstring(selected.count), std::to_wstring(totals.files)}),
            FormatText(TextId::GuiStatusVolumeTemplate, {FormatByteCount(selected.bytes), FormatByteCount(totals.bytes)}),
        }};

        RECT status_client{};
        GetClientRect(status_, &status_client);
        const int status_width = status_client.right - status_client.left;
        const UINT dpi = GetDpiForWindow(hwnd_);
        // SBARS_SIZEGRIP paints over the status control's right edge. Keep
        // every text pane to its left so the final confirmation count is not
        // obscured at any DPI.
        const int size_grip_width = StatusGripWidth(dpi);
        const int preview_area_width = PreviewStatusAreaWidth(dpi);
        const int usable_status_width = (std::max)(
            0,
            status_width - size_grip_width - preview_area_width - ScaleForDpi(2, dpi));
        const int part_padding = ScaleForDpi(12, dpi);
        const int minimum_message_width = ScaleForDpi(180, dpi);
        std::array<int, 4U> statistic_widths{};
        int required_width = minimum_message_width;
        for (std::size_t index = 0U; index < statistic_texts.size(); ++index) {
            statistic_widths[index] = MeasureTextWidth(statistic_texts[index]) + part_padding;
            required_width += statistic_widths[index];
        }

        if (usable_status_width < required_width) {
            const std::array<int, 2U> compact_part_edges{{usable_status_width, -1}};
            SendMessageW(
                status_,
                SB_SETPARTS,
                static_cast<WPARAM>(compact_part_edges.size()),
                reinterpret_cast<LPARAM>(compact_part_edges.data()));
            const std::wstring compact_status = FormatText(
                TextId::GuiStatusCompactTemplate,
                {CompactStatusText(), statistic_texts[0], statistic_texts[1], statistic_texts[2], statistic_texts[3]});
            SendMessageW(
                status_,
                SB_SETTEXTW,
                0,
                reinterpret_cast<LPARAM>(compact_status.c_str()));
            SendMessageW(status_, SB_SETTEXTW, 1, 0);
            return;
        }

        std::array<int, 5U> part_edges{};
        int right_edge = usable_status_width - (required_width - minimum_message_width);
        part_edges[0] = right_edge;
        for (std::size_t index = 0U; index < statistic_widths.size(); ++index) {
            right_edge += statistic_widths[index];
            part_edges[index + 1U] = right_edge;
        }
        SendMessageW(
            status_,
            SB_SETPARTS,
            static_cast<WPARAM>(part_edges.size()),
            reinterpret_cast<LPARAM>(part_edges.data()));
        SendMessageW(
            status_,
            SB_SETTEXTW,
            0,
            reinterpret_cast<LPARAM>(CompactStatusText().c_str()));
        for (std::size_t index = 0U; index < statistic_texts.size(); ++index) {
            SendMessageW(
                status_,
                SB_SETTEXTW,
                static_cast<WPARAM>(index + 1U),
                reinterpret_cast<LPARAM>(statistic_texts[index].c_str()));
        }
    }

    void StopSessionAndDiscardPendingEvents() {
        KillTimer(hwnd_, kScanEventDrainTimer);
        {
            std::scoped_lock lock(pending_scan_events_mutex_);
            accept_scan_events_ = false;
            discard_scan_events_for_stop_ = true;
            scan_event_drain_scheduled_ = false;
            pending_scan_events_.clear();
            pending_scan_event_space_.notify_all();
        }
        session_.reset();
    }

    HWND hwnd_{};
    HWND scope_label_{};
    HWND scope_combo_{};
    HWND scope_path_{};
    HWND browse_button_{};
    HWND edit_range_button_{};
    HWND minimum_size_label_{};
    HWND minimum_size_combo_{};
    HWND scan_order_label_{};
    HWND scan_order_combo_{};
    HWND verification_label_{};
    HWND verification_combo_{};
    HWND match_file_name_{};
    HWND results_{};
    HWND preview_pane_{};
    HWND preview_thumbnail_{};
    HWND preview_name_{};
    HWND preview_type_{};
    HWND preview_size_{};
    HWND preview_location_{};
    HWND preview_created_{};
    HWND preview_modified_{};
    HBITMAP preview_bitmap_{};
    std::jthread preview_worker_{};
    std::uint64_t preview_generation_{};
    std::optional<PreviewSelectionKey> preview_selection_key_{};
    int preview_request_width_{};
    bool preview_visible_{true};
    int preview_thumbnail_request_width_{};
    HIMAGELIST result_state_images_{};
    HWND logical_metric_{};
    HWND reclaimable_metric_{};
    HWND selected_metric_{};
    HWND status_{};
    bool preview_status_pressed_{};
    HFONT ui_font_{};
    ScanStatistics displayed_statistics_{};
    std::wstring status_text_{Text(TextId::GuiReady)};
    HWND range_editor_window_{};
    HWND scan_diagnostics_window_{};
    HWND cleanup_selection_window_{};
    HWND cleanup_results_window_{};
    ScanDiagnosticsWindow* scan_diagnostics_{};
    CleanupResultsWindow* cleanup_results_{};
    std::vector<std::filesystem::path> custom_include_paths_{};
    std::vector<std::filesystem::path> custom_exclude_paths_{};
    std::vector<ScanDiagnosticError> diagnostic_errors_{};
    LRESULT previous_scope_selection_{};
    std::wstring single_scope_path_{};
    std::mutex pending_scan_events_mutex_{};
    std::condition_variable pending_scan_event_space_{};
    std::deque<ScanEvent> pending_scan_events_{};
    bool accept_scan_events_{};
    bool discard_scan_events_for_stop_{};
    bool scan_event_drain_scheduled_{};
    std::mutex pending_cleanup_events_mutex_{};
    std::condition_variable pending_cleanup_event_space_{};
    std::deque<CleanupEvent> pending_cleanup_events_{};
    bool accept_cleanup_events_{};
    bool cleanup_event_drain_scheduled_{};
    bool cleanup_active_{};
    std::jthread cleanup_worker_{};
    std::deque<CleanupPlan> queued_cleanup_plans_{};
    std::wstring cleanup_session_id_{};
    std::map<std::wstring, std::uint64_t> selected_reclaimable_bytes_by_volume_{};
    std::vector<CleanupHistoryEntry> cleanup_history_entries_{};
    std::wstring cleanup_history_summary_{Text(TextId::GuiCleanupHistoryInitial)};
    ScanState displayed_control_state_{ScanState::Created};
    bool controls_state_initialized_{};
    std::unique_ptr<ScanSession> session_{};
    std::vector<std::shared_ptr<const DuplicateGroup>> result_groups_{};
    std::vector<bool> result_group_expanded_{};
    std::vector<std::vector<bool>> result_file_checked_{};
    std::vector<ResultDisplayRow> result_display_rows_{};
    std::optional<ResultCheckState> rendered_result_header_state_{};
    bool rebuilding_result_rows_{};
    std::array<bool, std::size(kResultColumns)> result_column_visible_{
        true, true, true, true, true, true, true};
};

} // namespace

int RunApplication(const HINSTANCE instance, const int show_command) {
    INITCOMMONCONTROLSEX common_controls{};
    common_controls.dwSize = sizeof(common_controls);
    common_controls.dwICC = ICC_BAR_CLASSES | ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&common_controls);

    MainWindow window{};
    if (!window.Create(instance, show_command)) {
        MessageBoxW(
            nullptr,
            Text(TextId::GuiMainWindowCreateFailed),
            Text(TextId::AppTitle),
            MB_OK | MB_ICONERROR);
        return 1;
    }

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (g_active_range_editor != nullptr && IsWindow(g_active_range_editor) != FALSE &&
            IsDialogMessageW(g_active_range_editor, &message) != FALSE) {
            continue;
        }
        if (g_active_cleanup_selection != nullptr && IsWindow(g_active_cleanup_selection) != FALSE &&
            IsDialogMessageW(g_active_cleanup_selection, &message) != FALSE) {
            continue;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}

} // namespace everytwins::gui
