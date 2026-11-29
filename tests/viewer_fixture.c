#include <windows.h>

static LRESULT CALLBACK stream_window(HWND window, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, w, l);
}

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE previous, _In_ PWSTR arguments, _In_ int show)
{
    (void)previous;
    (void)arguments;
    (void)show;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const WNDCLASSW type = { .hInstance = instance, .lpfnWndProc = stream_window, .lpszClassName = L"SDL_app" };
    if (!RegisterClassW(&type))
        return 1;
    HWND window = CreateWindowExW(WS_EX_NOACTIVATE, type.lpszClassName, L"RobloxBeta - Moonlight",
        WS_OVERLAPPEDWINDOW, -30000, -30000, 640, 360, NULL, NULL, instance, NULL);
    if (!window)
        return 2;
    ShowWindow(window, SW_SHOWNOACTIVATE);
    MSG message;
    while (GetMessageW(&message, NULL, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return 0;
}
