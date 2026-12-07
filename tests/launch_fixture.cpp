#include <windows.h>

namespace {

LRESULT CALLBACK fixture_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    WNDCLASSW type{};
    type.hInstance = instance;
    type.lpfnWndProc = fixture_proc;
    type.lpszClassName = L"QuietProcesses.LaunchFixture";
    if (!RegisterClassW(&type))
        return 1;
    const auto window = CreateWindowExW(0, type.lpszClassName, L"Quiet Processes test fixture",
        WS_OVERLAPPEDWINDOW, 20, 20, 240, 100, nullptr, nullptr, instance, nullptr);
    if (!window)
        return 1;
    ShowWindow(window, show);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return 0;
}
