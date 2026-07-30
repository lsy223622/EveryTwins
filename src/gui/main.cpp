#include "main_window.h"

int WINAPI wWinMain(
    const HINSTANCE instance,
    HINSTANCE,
    PWSTR,
    const int show_command) {
    return everytwins::gui::RunApplication(instance, show_command);
}
