#pragma once

#include "gui_common.h"

#include <filesystem>
#include <memory>
#include <vector>

namespace everytwins::gui {

class RangeEditorDialog final {
public:
    RangeEditorDialog(
        HWND owner,
        std::vector<std::filesystem::path> include_paths,
        std::vector<std::filesystem::path> exclude_paths);

    [[nodiscard]] HWND window() const noexcept {
        return window_;
    }

    [[nodiscard]] bool Create();

private:
    static LRESULT CALLBACK WindowProcedure(
        HWND window,
        UINT message,
        WPARAM w_param,
        LPARAM l_param);

    LRESULT HandleMessage(UINT message, WPARAM w_param, LPARAM l_param);
    [[nodiscard]] bool CreateControls();
    void HandleCommand(int command);
    void UpdateUiFont(UINT dpi);
    void LayoutControls() const;
    LRESULT HandleNotify(const NMHDR* notification);
    static void ConfigurePathList(HWND list);
    static void SetPathListItems(HWND list, const std::vector<std::filesystem::path>& paths);
    [[nodiscard]] static std::wstring PathListItemText(HWND list, int index);
    [[nodiscard]] static std::vector<std::filesystem::path> PathListItems(HWND list);
    static void UpdatePathListColumnWidth(HWND list);
    static void RemoveSelectedPath(HWND list);
    void AppendSelectedFolder(HWND target_list, const wchar_t* title) const;
    void CompleteAndDestroy();

    HWND owner_{};
    bool owner_disabled_{};
    bool* destroyed_flag_{};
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

} // namespace everytwins::gui
