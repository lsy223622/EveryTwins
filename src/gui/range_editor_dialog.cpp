#include "range_editor_dialog.h"

#include <algorithm>
#include <string>
#include <utility>

namespace everytwins::gui {

RangeEditorDialog::RangeEditorDialog(
    const HWND owner,
    std::vector<std::filesystem::path> include_paths,
    std::vector<std::filesystem::path> exclude_paths)
    : owner_(owner),
      include_paths_(std::move(include_paths)),
      exclude_paths_(std::move(exclude_paths)) {
}

bool RangeEditorDialog::Create() {
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.style = 0;
    window_class.lpfnWndProc = WindowProcedure;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    window_class.lpszClassName = kRangeEditorWindowClassName;
    if (RegisterClassExW(&window_class) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        delete this;
        return false;
    }

    const UINT dpi = GetDpiForWindow(owner_);
    UpdateUiFont(dpi);
    bool destroyed_in_ncdestroy = false;
    destroyed_flag_ = &destroyed_in_ncdestroy;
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
    if (!destroyed_in_ncdestroy) {
        destroyed_flag_ = nullptr;
    }
    if (window_ == nullptr) {
        if (!destroyed_in_ncdestroy) {
            delete this;
        }
        return false;
    }
    g_active_range_editor = window_;
    EnableWindow(owner_, FALSE);
    owner_disabled_ = true;
    ShowWindow(window_, SW_SHOW);
    UpdateWindow(window_);
    return true;
}

LRESULT CALLBACK RangeEditorDialog::WindowProcedure(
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

LRESULT RangeEditorDialog::HandleMessage(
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
        min_max->ptMinTrackSize.x = ScaleForDpi(460, dpi);
        min_max->ptMinTrackSize.y = ScaleForDpi(390, dpi);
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
        HandleCommand(LOWORD(w_param));
        return 0;
    case WM_NOTIFY:
        return HandleNotify(reinterpret_cast<NMHDR*>(l_param));
    case WM_CTLCOLORSTATIC:
        SetBkMode(reinterpret_cast<HDC>(w_param), TRANSPARENT);
        SetTextColor(reinterpret_cast<HDC>(w_param), GetSysColor(COLOR_WINDOWTEXT));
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

bool RangeEditorDialog::CreateControls() {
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

void RangeEditorDialog::HandleCommand(const int command) {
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

void RangeEditorDialog::UpdateUiFont(const UINT dpi) {
    HFONT replacement = CreateMessageFontForDpi(dpi);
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

void RangeEditorDialog::LayoutControls() const {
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

LRESULT RangeEditorDialog::HandleNotify(const NMHDR* notification) {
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

void RangeEditorDialog::ConfigurePathList(const HWND list) {
    ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    LVCOLUMNW column{};
    column.mask = LVCF_WIDTH;
    column.cx = 400;
    ListView_InsertColumn(list, 0, &column);
}

void RangeEditorDialog::SetPathListItems(const HWND list, const std::vector<std::filesystem::path>& paths) {
    ListView_DeleteAllItems(list);
    for (int index = 0; index < static_cast<int>(paths.size()); ++index) {
        std::wstring text = paths[static_cast<std::size_t>(index)].native();
        LVITEMW item{};
        item.mask = LVIF_TEXT;
        item.iItem = index;
        item.pszText = text.data();
        ListView_InsertItem(list, &item);
    }
}

std::wstring RangeEditorDialog::PathListItemText(const HWND list, const int index) {
    std::wstring text(32768U, L'\0');
    ListView_GetItemText(list, index, 0, text.data(), static_cast<int>(text.size()));
    return Trim(text.c_str());
}

std::vector<std::filesystem::path> RangeEditorDialog::PathListItems(const HWND list) {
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

void RangeEditorDialog::UpdatePathListColumnWidth(const HWND list) {
    RECT client{};
    GetClientRect(list, &client);
    ListView_SetColumnWidth(list, 0, (std::max)(1, static_cast<int>(client.right - client.left)));
}

void RangeEditorDialog::RemoveSelectedPath(const HWND list) {
    const int selected = ListView_GetNextItem(list, -1, LVNI_SELECTED);
    if (selected >= 0) {
        ListView_DeleteItem(list, selected);
    }
}

void RangeEditorDialog::AppendSelectedFolder(const HWND target_list, const wchar_t* title) const {
    const std::optional<std::wstring> selected = BrowseForFolderModern(window_, title);
    if (!selected.has_value() || selected->empty()) {
        return;
    }
    std::wstring path = *selected;
    LVITEMW item{};
    item.mask = LVIF_TEXT;
    item.iItem = ListView_GetItemCount(target_list);
    item.pszText = path.data();
    const int inserted = ListView_InsertItem(target_list, &item);
    if (inserted >= 0) {
        ListView_SetItemState(target_list, inserted, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(target_list, inserted, FALSE);
    }
}

void RangeEditorDialog::CompleteAndDestroy() {
    if (g_active_range_editor == window_) {
        g_active_range_editor = nullptr;
    }
    if (ui_font_ != nullptr) {
        DeleteObject(ui_font_);
        ui_font_ = nullptr;
    }
    if (owner_disabled_ && owner_ != nullptr && IsWindow(owner_) != FALSE) {
        EnableWindow(owner_, TRUE);
        SetForegroundWindow(owner_);
        RangeEditorResult* result = pending_result_.release();
        if (PostMessageW(owner_, kRangeEditorResultMessage, 0, reinterpret_cast<LPARAM>(result)) == FALSE) {
            delete result;
        }
    }
    if (destroyed_flag_ != nullptr) {
        *destroyed_flag_ = true;
    }
    window_ = nullptr;
    delete this;
}

} // namespace everytwins::gui
