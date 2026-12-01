#pragma once

#include "gui_common.h"

#include <string>
#include <vector>

namespace everytwins::gui {

class CleanupResultsWindow final {
public:
    CleanupResultsWindow(
        HWND owner,
        std::vector<CleanupHistoryEntry> entries,
        std::wstring summary);

    [[nodiscard]] HWND window() const noexcept {
        return window_;
    }

    [[nodiscard]] bool Create();
    void Append(const CleanupHistoryEntry& entry);
    void UpdateSummary(std::wstring summary);

private:
    static LRESULT CALLBACK WindowProcedure(
        HWND window,
        UINT message,
        WPARAM w_param,
        LPARAM l_param);

    LRESULT HandleMessage(UINT message, WPARAM w_param, LPARAM l_param);
    [[nodiscard]] bool CreateControls();
    void UpdateColumnWidths(UINT dpi) const;
    void AddColumn(int index, const wchar_t* title, int width_at_96_dpi) const;
    void AppendRow(const CleanupHistoryEntry& entry) const;
    void UpdateUiFont(UINT dpi);
    [[nodiscard]] int MeasureTextHeight() const;
    void LayoutControls() const;
    void CompleteAndDestroy();

    HWND owner_{};
    bool* destroyed_flag_{};
    HWND window_{};
    HWND summary_label_{};
    HWND records_{};
    HWND close_button_{};
    HFONT ui_font_{};
    std::vector<CleanupHistoryEntry> entries_{};
    std::wstring summary_{};
};

} // namespace everytwins::gui
