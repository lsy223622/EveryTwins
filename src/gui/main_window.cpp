#include "main_window.h"

#include "everytwins/scan_session.h"

#include <commctrl.h>
#include <shlobj_core.h>
#include <uxtheme.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cwctype>
#include <exception>
#include <filesystem>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace everytwins::gui {
namespace {

constexpr wchar_t kWindowClassName[] = L"EveryTwins.MainWindow";
constexpr wchar_t kWindowTitle[] = L"EveryTwins";
constexpr UINT kScanEventMessage = WM_APP + 101U;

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

struct ScanEventMessage final {
    ScanEvent event{};
};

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
        case kScanEventMessage: {
            std::unique_ptr<ScanEventMessage> payload(reinterpret_cast<ScanEventMessage*>(l_param));
            if (payload) {
                HandleScanEvent(payload->event);
            }
            return 0;
        }
        case WM_DESTROY:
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
        SendMessageW(scope_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"全部已索引文件"));
        SendMessageW(scope_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"指定文件夹"));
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
            MeasureTextWidth(L"全部已索引文件") + combo_insets);
        const int browse_width = (std::max)(
            ScaleForDpi(72, dpi),
            MeasureTextWidth(L"浏览…") + ScaleForDpi(20, dpi));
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
        MoveWindow(scope_path_, path_x, first_row_y, right - path_x - browse_width - gap, row_height, TRUE);
        MoveWindow(browse_button_, right - browse_width, first_row_y, browse_width, row_height, TRUE);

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
        case kControlBrowse:
            BrowseForScope();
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

    void UpdateScopeControls() {
        const bool specific_folder = SendMessageW(scope_combo_, CB_GETCURSEL, 0, 0) == 1;
        EnableWindow(scope_path_, specific_folder ? TRUE : FALSE);
        EnableWindow(browse_button_, specific_folder ? TRUE : FALSE);
    }

    void RememberScopePath(const std::wstring& path) const {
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
        if (SendMessageW(scope_combo_, CB_GETCURSEL, 0, 0) == 1) {
            const std::wstring scope_path = Trim(WindowText(scope_path_));
            if (scope_path.empty()) {
                MessageBoxW(hwnd_, L"请选择要包含的文件夹。", kWindowTitle, MB_OK | MB_ICONWARNING);
                return;
            }
            RememberScopePath(scope_path);
            options.query.include_paths.emplace_back(scope_path);
        }

        result_groups_.clear();
        ListView_SetItemCountEx(results_, 0, LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
        session_.reset();
        const HWND event_window = hwnd_;
        session_ = std::make_unique<ScanSession>(
            std::move(options),
            [event_window](const ScanEvent& event) {
                auto* payload = new ScanEventMessage{event};
                if (PostMessageW(
                        event_window,
                        kScanEventMessage,
                        0,
                        reinterpret_cast<LPARAM>(payload)) == FALSE) {
                    delete payload;
                }
            });
        if (!session_->Start()) {
            SetStatus(L"无法启动扫描会话。");
            session_.reset();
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
            session_->RequestStop();
            SetControlsForState(ScanState::Cancelling);
            SetStatus(L"正在停止扫描…");
        }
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
    }

    void SetControlsForState(const ScanState state) {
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
        const bool specific_folder = SendMessageW(scope_combo_, CB_GETCURSEL, 0, 0) == 1;
        EnableWindow(scope_path_, !active && specific_folder ? TRUE : FALSE);
        EnableWindow(browse_button_, !active && specific_folder ? TRUE : FALSE);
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

    void SetStatus(const std::wstring& text) const {
        SendMessageW(status_, SB_SETTEXTW, 0, reinterpret_cast<LPARAM>(text.c_str()));
    }

    void StopSessionAndDiscardPendingEvents() {
        session_.reset();
        MSG message{};
        while (PeekMessageW(&message, hwnd_, kScanEventMessage, kScanEventMessage, PM_REMOVE) != FALSE) {
            delete reinterpret_cast<ScanEventMessage*>(message.lParam);
        }
    }

    HWND hwnd_{};
    HWND scope_label_{};
    HWND scope_combo_{};
    HWND scope_path_{};
    HWND browse_button_{};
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
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}

} // namespace everytwins::gui
