#include "scan_diagnostics_window.h"

#include <uxtheme.h>

#include <algorithm>
#include <string>
#include <utility>

namespace everytwins::gui {

ScanDiagnosticsWindow::ScanDiagnosticsWindow(
    const HWND owner,
    ScanStatistics statistics,
    std::vector<ScanDiagnosticError> errors)
    : owner_(owner),
      statistics_(std::move(statistics)),
      errors_(std::move(errors)) {
}

bool ScanDiagnosticsWindow::Create() {
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.style = 0;
    window_class.lpfnWndProc = WindowProcedure;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    window_class.lpszClassName = kScanDiagnosticsWindowClassName;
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

void ScanDiagnosticsWindow::UpdateStatistics(const ScanStatistics& statistics) {
    statistics_ = statistics;
    RefreshSummaryRows();
}

void ScanDiagnosticsWindow::AppendError(const ScanDiagnosticError& error) {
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

void ScanDiagnosticsWindow::ResetErrors() {
    errors_.clear();
    PopulateErrors();
}

LRESULT CALLBACK ScanDiagnosticsWindow::WindowProcedure(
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

LRESULT ScanDiagnosticsWindow::HandleMessage(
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
        min_max->ptMinTrackSize.x = ScaleForDpi(620, dpi);
        min_max->ptMinTrackSize.y = ScaleForDpi(420, dpi);
        return 0;
    }
    case WM_DPICHANGED: {
        const UINT new_dpi = HIWORD(w_param);
        UpdateUiFont(new_dpi);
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

bool ScanDiagnosticsWindow::CreateControls() {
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

std::wstring ScanDiagnosticsWindow::FormatError(const ScanDiagnosticError& error) {
    return error.path.empty()
        ? FormatText(TextId::GuiSessionErrorTemplate, {error.message})
        : FormatText(TextId::GuiPathErrorTemplate, {error.path.native(), error.message});
}

void ScanDiagnosticsWindow::RefreshSummaryRows() const {
    if (summary_rows_[0] == nullptr) {
        return;
    }
    const auto rows = SummaryRows();
    for (std::size_t index = 0U; index < rows.size(); ++index) {
        SetWindowTextW(summary_rows_[index], rows[index].c_str());
    }
}

void ScanDiagnosticsWindow::PopulateErrors() {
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

std::array<std::wstring, 7U> ScanDiagnosticsWindow::SummaryRows() const {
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

void ScanDiagnosticsWindow::UpdateUiFont(const UINT dpi) {
    HFONT replacement = CreateMessageFontForDpi(dpi);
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

void ScanDiagnosticsWindow::LayoutControls() const {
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

void ScanDiagnosticsWindow::CompleteAndDestroy() {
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
    if (destroyed_flag_ != nullptr) {
        *destroyed_flag_ = true;
    }
    window_ = nullptr;
    delete this;
}

} // namespace everytwins::gui
