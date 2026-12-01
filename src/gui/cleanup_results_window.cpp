#include "cleanup_results_window.h"

#include <uxtheme.h>

#include <algorithm>
#include <array>
#include <utility>

namespace everytwins::gui {

CleanupResultsWindow::CleanupResultsWindow(
    const HWND owner,
    std::vector<CleanupHistoryEntry> entries,
    std::wstring summary)
    : owner_(owner),
      entries_(std::move(entries)),
      summary_(std::move(summary)) {
}

bool CleanupResultsWindow::Create() {
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.style = 0;
    window_class.lpfnWndProc = WindowProcedure;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    window_class.lpszClassName = kCleanupResultsWindowClassName;
    if (RegisterClassExW(&window_class) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        delete this;
        return false;
    }

    const UINT dpi = GetDpiForWindow(owner_);
    UpdateUiFont(dpi);
    bool destroyed_in_ncdestroy = false;
    destroyed_flag_ = &destroyed_in_ncdestroy;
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
    if (!destroyed_in_ncdestroy) {
        destroyed_flag_ = nullptr;
    }
    if (window_ == nullptr) {
        if (!destroyed_in_ncdestroy) {
            delete this;
        }
        return false;
    }
    ShowWindow(window_, SW_SHOW);
    UpdateWindow(window_);
    return true;
}

void CleanupResultsWindow::Append(const CleanupHistoryEntry& entry) {
    if (entries_.size() == kMaximumCleanupHistoryEntries) {
        entries_.erase(entries_.begin());
        if (records_ != nullptr) {
            ListView_DeleteItem(records_, 0);
        }
    }
    entries_.push_back(entry);
    AppendRow(entries_.back());
}

void CleanupResultsWindow::UpdateSummary(std::wstring summary) {
    summary_ = std::move(summary);
    if (summary_label_ != nullptr) {
        SetWindowTextW(summary_label_, summary_.c_str());
    }
}

LRESULT CALLBACK CleanupResultsWindow::WindowProcedure(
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

LRESULT CleanupResultsWindow::HandleMessage(
    const UINT message,
    const WPARAM w_param,
    const LPARAM l_param) {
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
        const UINT new_dpi = HIWORD(w_param);
        UpdateUiFont(new_dpi);
        UpdateColumnWidths(new_dpi);
        const auto* suggested = reinterpret_cast<const RECT*>(l_param);
        if (SetWindowPos(
            window_,
            nullptr,
            suggested->left,
            suggested->top,
            suggested->right - suggested->left,
            suggested->bottom - suggested->top,
            SWP_NOZORDER | SWP_NOACTIVATE) == FALSE) {
            LayoutControls();
        }
        return 0;
    }
    case WM_SETTINGCHANGE:
        if (w_param != SPI_SETNONCLIENTMETRICS) {
            return 0;
        }
        [[fallthrough]];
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

bool CleanupResultsWindow::CreateControls() {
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

void CleanupResultsWindow::UpdateColumnWidths(const UINT dpi) const {
    if (records_ == nullptr) {
        return;
    }
    constexpr std::array<int, 4U> kColumnWidthsAt96Dpi{{150, 110, 360, 280}};
    for (int index = 0; index < static_cast<int>(kColumnWidthsAt96Dpi.size()); ++index) {
        ListView_SetColumnWidth(
            records_,
            index,
            ScaleForDpi(kColumnWidthsAt96Dpi[static_cast<std::size_t>(index)], dpi));
    }
}

void CleanupResultsWindow::AddColumn(
    const int index,
    const wchar_t* title,
    const int width_at_96_dpi) const {
    LVCOLUMNW column{};
    column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    column.pszText = const_cast<wchar_t*>(title);
    column.cx = ScaleForDpi(width_at_96_dpi, GetDpiForWindow(window_));
    column.iSubItem = index;
    ListView_InsertColumn(records_, index, &column);
}

void CleanupResultsWindow::AppendRow(const CleanupHistoryEntry& entry) const {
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

void CleanupResultsWindow::UpdateUiFont(const UINT dpi) {
    HFONT replacement = CreateMessageFontForDpi(dpi);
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

int CleanupResultsWindow::MeasureTextHeight() const {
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

void CleanupResultsWindow::LayoutControls() const {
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

void CleanupResultsWindow::CompleteAndDestroy() {
    const HWND completed_window = window_;
    if (ui_font_ != nullptr) {
        DeleteObject(ui_font_);
        ui_font_ = nullptr;
    }
    if (destroyed_flag_ != nullptr) {
        *destroyed_flag_ = true;
    }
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

} // namespace everytwins::gui
