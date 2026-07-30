#include "main_window.h"

#include "everytwins/scan_session.h"

#include <commctrl.h>
#include <shlobj_core.h>
#include <uxtheme.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <condition_variable>
#include <cstdint>
#include <cwctype>
#include <deque>
#include <exception>
#include <filesystem>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace everytwins::gui {
namespace {

constexpr wchar_t kWindowClassName[] = L"EveryTwins.MainWindow";
constexpr wchar_t kRangeEditorWindowClassName[] = L"EveryTwins.RangeEditor";
constexpr wchar_t kWindowTitle[] = L"EveryTwins";
constexpr UINT kScanEventMessage = WM_APP + 101U;
constexpr UINT kRangeEditorResultMessage = WM_APP + 102U;
constexpr UINT_PTR kScanEventDrainTimer = 1U;
constexpr std::size_t kMaximumPendingScanEvents = 256U;
constexpr std::size_t kScanEventDrainBatchSize = 32U;

// The range editor is a separately created native window, so the standard
// message loop needs this handle to provide dialog-style Tab and Escape keys.
HWND g_active_range_editor{};

constexpr int kCommandScanStart = 1001;
constexpr int kCommandScanPause = 1002;
constexpr int kCommandScanStop = 1003;
constexpr int kCommandAbout = 1004;
constexpr int kControlScope = 2001;
constexpr int kControlScopePath = 2002;
constexpr int kControlBrowse = 2003;
constexpr int kControlMinimumSize = 2004;
constexpr int kControlScanOrder = 2005;
constexpr int kControlResults = 2006;
constexpr int kControlVerificationMode = 2007;
constexpr int kControlMatchFileName = 2008;
constexpr int kControlEditRange = 2009;

constexpr int kRangeIncludeList = 3001;
constexpr int kRangeExcludeList = 3002;
constexpr int kRangeIncludeBrowse = 3003;
constexpr int kRangeExcludeBrowse = 3004;
constexpr int kRangeIncludeRemove = 3005;
constexpr int kRangeExcludeRemove = 3006;

struct ResultColumnSpec final {
    const wchar_t* title;
    int minimum_width_at_96_dpi;
};

constexpr ResultColumnSpec kResultColumns[] = {
    {L"文件大小", 130},
    {L"副本", 70},
    {L"逻辑重复数据", 150},
    {L"确认方式", 175},
    {L"示例路径", 360},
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
    if (text == L"不限" || text == L"unlimited" || text == L"0") {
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
    constexpr std::wstring_view units[] = {L"B", L"KiB", L"MiB", L"GiB", L"TiB"};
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
            L"编辑扫描范围",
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

        include_label_ = create(L"STATIC", L"包含目录", SS_LEFT | SS_CENTERIMAGE, 0);
        include_list_ = create(
            WC_LISTVIEWW,
            L"",
            LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_EDITLABELS | LVS_NOCOLUMNHEADER | WS_TABSTOP,
            kRangeIncludeList,
            WS_EX_CLIENTEDGE);
        include_browse_ = create(L"BUTTON", L"添加…", BS_PUSHBUTTON | WS_TABSTOP, kRangeIncludeBrowse);
        include_remove_ = create(L"BUTTON", L"移除", BS_PUSHBUTTON | WS_TABSTOP, kRangeIncludeRemove);
        exclude_label_ = create(L"STATIC", L"排除目录", SS_LEFT | SS_CENTERIMAGE, 0);
        exclude_list_ = create(
            WC_LISTVIEWW,
            L"",
            LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_EDITLABELS | LVS_NOCOLUMNHEADER | WS_TABSTOP,
            kRangeExcludeList,
            WS_EX_CLIENTEDGE);
        exclude_browse_ = create(L"BUTTON", L"添加…", BS_PUSHBUTTON | WS_TABSTOP, kRangeExcludeBrowse);
        exclude_remove_ = create(L"BUTTON", L"移除", BS_PUSHBUTTON | WS_TABSTOP, kRangeExcludeRemove);
        accept_button_ = create(L"BUTTON", L"确定", BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK);
        cancel_button_ = create(L"BUTTON", L"取消", BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL);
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
            AppendSelectedFolder(include_list_, L"选择要包含的文件夹");
            return;
        case kRangeExcludeBrowse:
            AppendSelectedFolder(exclude_list_, L"选择要排除的文件夹");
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

class MainWindow final {
public:
    ~MainWindow() {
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
            kWindowTitle,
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
            LayoutControls();
            return 0;
        case WM_COMMAND:
            HandleCommand(LOWORD(w_param), HIWORD(w_param));
            return 0;
        case WM_NOTIFY:
            HandleNotify(reinterpret_cast<NMHDR*>(l_param));
            return 0;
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
        case WM_TIMER:
            if (w_param == kScanEventDrainTimer) {
                KillTimer(hwnd_, kScanEventDrainTimer);
                DrainPendingScanEvents();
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
        case WM_DESTROY:
            if (range_editor_window_ != nullptr && IsWindow(range_editor_window_) != FALSE) {
                DestroyWindow(range_editor_window_);
            }
            StopSessionAndDiscardPendingEvents();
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

        scope_label_ = create(L"STATIC", L"扫描范围", SS_LEFT | SS_CENTERIMAGE | SS_NOPREFIX, 0);
        scope_combo_ = create(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, kControlScope);
        SendMessageW(scope_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"全部已索引的文件"));
        SendMessageW(scope_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"指定单个文件夹"));
        SendMessageW(scope_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"自定义包含/排除范围"));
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
        browse_button_ = create(L"BUTTON", L"浏览…", BS_PUSHBUTTON | WS_TABSTOP, kControlBrowse);
        edit_range_button_ = create(L"BUTTON", L"编辑范围…", BS_PUSHBUTTON | WS_TABSTOP, kControlEditRange);

        minimum_size_label_ = create(L"STATIC", L"最小大小", SS_LEFT | SS_CENTERIMAGE | SS_NOPREFIX, 0);
        minimum_size_combo_ = create(L"COMBOBOX", L"", CBS_DROPDOWN | WS_VSCROLL | WS_TABSTOP, kControlMinimumSize);
        for (const wchar_t* option : {L"1 MiB", L"10 MiB", L"100 MiB", L"1 GiB", L"不限"}) {
            SendMessageW(minimum_size_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(option));
        }
        SendMessageW(minimum_size_combo_, CB_SETCURSEL, 0, 0);

        scan_order_label_ = create(L"STATIC", L"扫描顺序", SS_LEFT | SS_CENTERIMAGE | SS_NOPREFIX, 0);
        scan_order_combo_ = create(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, kControlScanOrder);
        SendMessageW(scan_order_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"文件大小：从大到小"));
        SendMessageW(scan_order_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"文件大小：从小到大"));
        SendMessageW(scan_order_combo_, CB_SETCURSEL, 0, 0);

        verification_label_ = create(L"STATIC", L"验证方式", SS_LEFT | SS_CENTERIMAGE | SS_NOPREFIX, 0);
        verification_combo_ = create(
            L"COMBOBOX",
            L"",
            CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
            kControlVerificationMode);
        for (const wchar_t* option : {
                 L"仅元数据（不读取文件）",
                 L"采样哈希（候选）",
                 L"完整 BLAKE3（推荐）",
                 L"全字节比对（大文件先采样）"}) {
            SendMessageW(verification_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(option));
        }
        SendMessageW(verification_combo_, CB_SETCURSEL, 2, 0);

        match_file_name_ = create(
            L"BUTTON",
            L"仅同名",
            BS_AUTOCHECKBOX | WS_TABSTOP,
            kControlMatchFileName);

        results_ = CreateWindowExW(
            WS_EX_CLIENTEDGE,
            WC_LISTVIEWW,
            nullptr,
            WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS | LVS_SINGLESEL,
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
        for (int index = 0; index < static_cast<int>(std::size(kResultColumns)); ++index) {
            AddResultColumn(index, kResultColumns[index]);
        }

        logical_metric_ = create(
            L"STATIC",
            L"逻辑重复数据：0 B",
            SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX,
            0);
        reclaimable_metric_ = create(
            L"STATIC",
            L"最大预计可释放分配空间：待硬链接/物理空间统计完成后提供",
            SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX,
            0);
        selected_metric_ = create(
            L"STATIC",
            L"当前选择预计释放（按卷）：尚未实现删除选择",
            SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX,
            0);
        status_ = CreateWindowExW(
            0,
            STATUSCLASSNAMEW,
            L"就绪。Everything 1.5 必须在同一用户和权限级别下运行。",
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

        CreateApplicationMenu();
        SetControlsForState(ScanState::Created);
        UpdateScopeControls();
        LayoutControls();
        return true;
    }

    void CreateApplicationMenu() {
        HMENU menu = CreateMenu();
        AppendMenuW(menu, MF_STRING, kCommandScanStart, L"开始扫描");
        AppendMenuW(menu, MF_STRING, kCommandScanPause, L"暂停");
        AppendMenuW(menu, MF_STRING, kCommandScanStop, L"停止");
        HMENU help_menu = CreatePopupMenu();
        AppendMenuW(help_menu, MF_STRING, kCommandAbout, L"关于 EveryTwins");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(help_menu), L"帮助");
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
            ListView_SetColumnWidth(results_, index, ResultColumnWidth(kResultColumns[index], dpi));
        }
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
        const int scope_label_width = label_width(L"扫描范围");
        const int minimum_size_label_width = label_width(L"最小大小");
        const int scan_order_label_width = label_width(L"扫描顺序");
        const int verification_label_width = label_width(L"验证方式");
        const int scope_width = (std::max)(
            ScaleForDpi(168, dpi),
            MeasureTextWidth(L"全部已索引的文件") + combo_insets);
        const int browse_width = (std::max)(
            ScaleForDpi(72, dpi),
            MeasureTextWidth(L"浏览…") + ScaleForDpi(20, dpi));
        const int edit_range_width = (std::max)(
            ScaleForDpi(88, dpi),
            MeasureTextWidth(L"编辑范围…") + ScaleForDpi(20, dpi));
        const int minimum_combo_width = (std::max)(
            ScaleForDpi(118, dpi),
            MeasureTextWidth(L"100 MiB") + combo_insets);
        const int match_file_name_width =
            MeasureTextWidth(L"仅同名") + GetSystemMetricsForDpi(SM_CXMENUCHECK, dpi) + ScaleForDpi(8, dpi);
        const int order_combo_width = (std::max)(
            ScaleForDpi(160, dpi),
            MeasureTextWidth(L"文件大小：从小到大") + combo_insets);
        const int verification_combo_width = (std::max)(
            ScaleForDpi(200, dpi),
            MeasureTextWidth(L"全字节比对（大文件先采样）") + combo_insets);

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
        const int metric_gap = ScaleForDpi(2, dpi);
        const int metrics_height = row_height * 3 + metric_gap * 2;
        SendMessageW(status_, SB_SETMINHEIGHT, row_height, 0);
        SendMessageW(status_, WM_SIZE, 0, 0);
        UpdateStatusBar();
        RECT status_rect{};
        GetWindowRect(status_, &status_rect);
        const int status_height = status_rect.bottom - status_rect.top;
        const int metrics_y = (std::max)(controls_bottom + gap, client_height - status_height - metrics_height);
        const int list_y = controls_bottom + gap;
        const int list_height = (std::max)(row_height * 3, metrics_y - list_y - gap);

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

        MoveWindow(results_, margin, list_y, client_width - 2 * margin, list_height, TRUE);
        MoveWindow(logical_metric_, margin, metrics_y, client_width - 2 * margin, row_height, TRUE);
        MoveWindow(reclaimable_metric_, margin, metrics_y + row_height + metric_gap, client_width - 2 * margin, row_height, TRUE);
        MoveWindow(selected_metric_, margin, metrics_y + (row_height + metric_gap) * 2, client_width - 2 * margin, row_height, TRUE);
    }

    void HandleCommand(const int command, const int notification) {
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
        case kCommandAbout:
            MessageBoxW(
                hwnd_,
                L"EveryTwins 使用 Everything 1.5 提供候选元数据，并只对候选进行内容验证。\n\n"
                L"验证方式可选择元数据、采样哈希、完整 BLAKE3 或全字节比对。"
                L"回收站删除、硬链接物理空间统计和哈希缓存仍在后续里程碑。",
                kWindowTitle,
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

    void HandleNotify(const NMHDR* notification) {
        if (notification == nullptr || notification->idFrom != kControlResults ||
            notification->code != LVN_GETDISPINFOW) {
            return;
        }
        auto* display = reinterpret_cast<NMLVDISPINFOW*>(const_cast<NMHDR*>(notification));
        if ((display->item.mask & LVIF_TEXT) == 0U || display->item.iItem < 0 ||
            static_cast<std::size_t>(display->item.iItem) >= result_groups_.size()) {
            return;
        }
        const DuplicateGroup& group = *result_groups_[static_cast<std::size_t>(display->item.iItem)];
        std::wstring text;
        switch (display->item.iSubItem) {
        case 0:
            text = FormatByteCount(group.file_size);
            break;
        case 1:
            text = std::to_wstring(group.files.size());
            break;
        case 2:
            text = FormatByteCount(group.file_size * static_cast<std::uint64_t>(group.files.size()));
            break;
        case 3:
            switch (group.verification) {
            case DuplicateVerification::SameSizeCandidate:
                text = L"同尺寸候选（未读取）";
                break;
            case DuplicateVerification::SampleHashCandidate:
                text = L"采样哈希候选（未确认）";
                break;
            case DuplicateVerification::FullBlake3:
                text = L"完整 BLAKE3 已确认";
                break;
            case DuplicateVerification::ByteForByte:
                text = L"全字节比对已确认";
                break;
            }
            break;
        case 4:
            if (!group.files.empty()) {
                text = group.files.front().path.native();
            }
            break;
        default:
            break;
        }
        wcsncpy_s(display->item.pszText, display->item.cchTextMax, text.c_str(), _TRUNCATE);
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
        const std::wstring summary =
            L"包含 " + std::to_wstring(custom_include_paths_.size()) + L" 个目录；排除 " +
            std::to_wstring(custom_exclude_paths_.size()) + L" 个目录";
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
            MessageBoxW(hwnd_, L"无法创建范围编辑窗口。", kWindowTitle, MB_OK | MB_ICONERROR);
            return;
        }
        range_editor_window_ = editor->window();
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
        browse.lpszTitle = L"选择要包含的文件夹";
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
                L"最小大小格式无效。请使用例如 10 MiB、1 GiB 或“不限”。",
                kWindowTitle,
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
                MessageBoxW(hwnd_, L"请选择要包含的文件夹。", kWindowTitle, MB_OK | MB_ICONWARNING);
                return;
            }
            RememberScopePath(scope_path);
            options.query.include_paths.emplace_back(scope_path);
        } else if (scope_selection == 2) {
            if (custom_include_paths_.empty() && custom_exclude_paths_.empty()) {
                MessageBoxW(
                    hwnd_,
                    L"请先在“编辑范围…”中添加至少一个包含或排除目录。",
                    kWindowTitle,
                    MB_OK | MB_ICONWARNING);
                return;
            }
            options.query.include_paths = custom_include_paths_;
            options.query.exclude_paths = custom_exclude_paths_;
        }

        result_groups_.clear();
        ListView_SetItemCountEx(results_, 0, LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
        StopSessionAndDiscardPendingEvents();
        PreparePendingScanEvents();
        session_ = std::make_unique<ScanSession>(
            std::move(options),
            [this](const ScanEvent& event) {
                QueueScanEvent(event);
            });
        if (!session_->Start()) {
            SetStatus(L"无法启动扫描会话。");
            StopSessionAndDiscardPendingEvents();
            return;
        }
        SetControlsForState(ScanState::Discovering);
        SetStatus(L"正在连接 Everything 并获取候选文件…");
        UpdateMetrics(session_->statistics());
    }

    void TogglePause() {
        if (!session_) {
            return;
        }
        if (session_->state() == ScanState::Paused) {
            session_->Resume();
            SetStatus(L"正在继续扫描…");
        } else if (session_->state() == ScanState::Discovering || session_->state() == ScanState::Scanning) {
            session_->RequestPause();
            SetStatus(L"将在当前安全读取边界暂停…");
        }
    }

    void StopScan() {
        if (session_ && !IsTerminalState(session_->state())) {
            DiscardPendingScanEventsForStop();
            session_->RequestStop();
            SetControlsForState(ScanState::Cancelling);
            SetStatus(L"正在停止扫描…");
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
        UpdateMetrics(event.statistics);
        if (event.duplicate_group) {
            result_groups_.push_back(event.duplicate_group);
            const int item_count = static_cast<int>((std::min)(
                result_groups_.size(),
                static_cast<std::size_t>((std::numeric_limits<int>::max)())));
            ListView_SetItemCountEx(results_, item_count, LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
            if (item_count > 0) {
                ListView_RedrawItems(results_, item_count - 1, item_count - 1);
            }
            switch (event.duplicate_group->verification) {
            case DuplicateVerification::SameSizeCandidate:
                SetStatus(L"已发现一组同尺寸候选；扫描仍在继续。");
                break;
            case DuplicateVerification::SampleHashCandidate:
                SetStatus(L"已发现一组采样匹配候选；扫描仍在继续。");
                break;
            case DuplicateVerification::FullBlake3:
                SetStatus(L"已确认一组完整 BLAKE3 内容重复文件；扫描仍在继续。");
                break;
            case DuplicateVerification::ByteForByte:
                SetStatus(L"已按全字节比对确认一组重复文件；扫描仍在继续。");
                break;
            }
        } else if (!event.message.empty()) {
            SetStatus(event.message);
        } else if (event.kind == ScanEventKind::Progress && !event.statistics.current_path.empty()) {
            SetStatus(
                L"正在验证：" + event.statistics.current_path.native() + L"（" +
                FormatByteCount(event.statistics.current_file_bytes_read) + L" / " +
                FormatByteCount(event.statistics.current_file_total_bytes) + L"）");
        }
        SetControlsForState(event.state);
    }

    void UpdateMetrics(const ScanStatistics& statistics) {
        displayed_statistics_ = statistics;
        SetWindowTextW(
            logical_metric_,
            (L"逻辑重复数据：" + FormatByteCount(statistics.logical_duplicate_bytes) + L"（" +
             std::to_wstring(statistics.confirmed_duplicate_groups) + L" 组，" +
             std::to_wstring(statistics.confirmed_duplicate_files) + L" 个路径）")
                .c_str());
        SetWindowTextW(
            reclaimable_metric_,
            L"最大预计可释放分配空间：待硬链接/物理空间统计完成后提供（不以逻辑大小替代）");
        SetWindowTextW(
            selected_metric_,
            L"当前选择预计释放（按卷）：尚未实现删除选择；回收站删除与审计将在后续里程碑接入");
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
                is_paused ? L"继续" : L"暂停");
            EnableMenuItem(menu, kCommandScanStart, MF_BYCOMMAND | (active ? MF_GRAYED : MF_ENABLED));
            EnableMenuItem(menu, kCommandScanPause, MF_BYCOMMAND | (can_pause ? MF_ENABLED : MF_GRAYED));
            EnableMenuItem(menu, kCommandScanStop, MF_BYCOMMAND | (active ? MF_ENABLED : MF_GRAYED));
            DrawMenuBar(hwnd_);
        }
    }

    void SetStatus(std::wstring text) {
        status_text_ = std::move(text);
        UpdateStatusBar();
    }

    void UpdateStatusBar() const {
        if (status_ == nullptr) {
            return;
        }

        const QueryStatistics& query = displayed_statistics_.query;
        std::uint64_t skipped = SaturatingAdd(
            query.skipped_outside_scope_count,
            query.skipped_root_result_count);
        skipped = SaturatingAdd(skipped, query.skipped_reparse_point_count);
        skipped = SaturatingAdd(skipped, query.skipped_unsupported_volume_count);
        skipped = SaturatingAdd(skipped, query.skipped_invalid_result_count);

        const std::array<std::wstring, 4U> statistic_texts = {{
            L"候选：" + std::to_wstring(query.emitted_candidate_count) + L"（跳过 " +
                std::to_wstring(skipped) + L"）",
            L"已检查：" + std::to_wstring(displayed_statistics_.candidate_groups_completed) + L" 组",
            L"验证：采样 " + std::to_wstring(displayed_statistics_.sample_files_hashed) +
                L"，完整 " + std::to_wstring(displayed_statistics_.full_hash_files_hashed) +
                L"，比对 " + std::to_wstring(displayed_statistics_.byte_comparison_attempts),
            L"已确认：" + std::to_wstring(displayed_statistics_.confirmed_duplicate_groups) +
                L" 组 / " + std::to_wstring(displayed_statistics_.confirmed_duplicate_files) + L" 个",
        }};

        RECT status_client{};
        GetClientRect(status_, &status_client);
        const int status_width = status_client.right - status_client.left;
        const UINT dpi = GetDpiForWindow(hwnd_);
        // SBARS_SIZEGRIP paints over the status control's right edge. Keep
        // every text pane to its left so the final confirmation count is not
        // obscured at any DPI.
        const int size_grip_width = GetSystemMetricsForDpi(SM_CXVSCROLL, dpi) + ScaleForDpi(2, dpi);
        const int usable_status_width = (std::max)(0, status_width - size_grip_width);
        const int part_padding = ScaleForDpi(12, dpi);
        const int minimum_message_width = ScaleForDpi(200, dpi);
        std::array<int, 4U> statistic_widths{};
        int required_width = minimum_message_width;
        for (std::size_t index = 0U; index < statistic_texts.size(); ++index) {
            statistic_widths[index] = MeasureTextWidth(statistic_texts[index]) + part_padding;
            required_width += statistic_widths[index];
        }

        if (usable_status_width < required_width) {
            const int single_part = -1;
            SendMessageW(status_, SB_SETPARTS, 1, reinterpret_cast<LPARAM>(&single_part));
            SendMessageW(
                status_,
                SB_SETTEXTW,
                0,
                reinterpret_cast<LPARAM>(status_text_.c_str()));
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
            reinterpret_cast<LPARAM>(status_text_.c_str()));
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
    HWND logical_metric_{};
    HWND reclaimable_metric_{};
    HWND selected_metric_{};
    HWND status_{};
    HFONT ui_font_{};
    ScanStatistics displayed_statistics_{};
    std::wstring status_text_{L"就绪。Everything 1.5 必须在同一用户和权限级别下运行。"};
    HWND range_editor_window_{};
    std::vector<std::filesystem::path> custom_include_paths_{};
    std::vector<std::filesystem::path> custom_exclude_paths_{};
    LRESULT previous_scope_selection_{};
    std::wstring single_scope_path_{};
    std::mutex pending_scan_events_mutex_{};
    std::condition_variable pending_scan_event_space_{};
    std::deque<ScanEvent> pending_scan_events_{};
    bool accept_scan_events_{};
    bool discard_scan_events_for_stop_{};
    bool scan_event_drain_scheduled_{};
    ScanState displayed_control_state_{ScanState::Created};
    bool controls_state_initialized_{};
    std::unique_ptr<ScanSession> session_{};
    std::vector<std::shared_ptr<const DuplicateGroup>> result_groups_{};
};

} // namespace

int RunApplication(const HINSTANCE instance, const int show_command) {
    INITCOMMONCONTROLSEX common_controls{};
    common_controls.dwSize = sizeof(common_controls);
    common_controls.dwICC = ICC_BAR_CLASSES | ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&common_controls);

    MainWindow window{};
    if (!window.Create(instance, show_command)) {
        MessageBoxW(nullptr, L"无法创建 EveryTwins 主窗口。", kWindowTitle, MB_OK | MB_ICONERROR);
        return 1;
    }

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (g_active_range_editor != nullptr && IsWindow(g_active_range_editor) != FALSE &&
            IsDialogMessageW(g_active_range_editor, &message) != FALSE) {
            continue;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}

} // namespace everytwins::gui
