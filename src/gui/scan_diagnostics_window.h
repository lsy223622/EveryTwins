#pragma once

#include "gui_common.h"

#include <array>
#include <vector>

namespace everytwins::gui {

class ScanDiagnosticsWindow final {
public:
    ScanDiagnosticsWindow(
        HWND owner,
        ScanStatistics statistics,
        std::vector<ScanDiagnosticError> errors);

    [[nodiscard]] HWND window() const noexcept {
        return window_;
    }

    [[nodiscard]] bool Create();
    void UpdateStatistics(const ScanStatistics& statistics);
    void AppendError(const ScanDiagnosticError& error);
    void ResetErrors();

private:
    static LRESULT CALLBACK WindowProcedure(
        HWND window,
        UINT message,
        WPARAM w_param,
        LPARAM l_param);

    LRESULT HandleMessage(UINT message, WPARAM w_param, LPARAM l_param);
    [[nodiscard]] bool CreateControls();
    [[nodiscard]] static std::wstring FormatError(const ScanDiagnosticError& error);
    void RefreshSummaryRows() const;
    void PopulateErrors();
    [[nodiscard]] std::array<std::wstring, 7U> SummaryRows() const;
    void UpdateUiFont(UINT dpi);
    void LayoutControls() const;
    void CompleteAndDestroy();

    HWND owner_{};
    bool* destroyed_flag_{};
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

} // namespace everytwins::gui
