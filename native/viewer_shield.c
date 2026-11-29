#include "viewer_shield.h"

static LRESULT CALLBACK shield_window(HWND window, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_MOUSEACTIVATE)
        return MA_NOACTIVATEANDEAT;
    if (message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL || message == WM_CONTEXTMENU)
        return 0;
    return DefWindowProcW(window, message, w, l);
}

bool space_shield_create(SpaceViewerShield *shield, HWND owner, HWND viewport)
{
    const wchar_t window_class[] = L"RobloxSpaceInputShield";
    const HINSTANCE instance = GetModuleHandleW(NULL);
    const WNDCLASSW type = { .hInstance = instance, .lpszClassName = window_class,
        .lpfnWndProc = shield_window, .hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH) };
    if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;
    HWND window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
        window_class, L"", WS_POPUP, 0, 0, 0, 0, owner, NULL, instance, NULL);
    if (!window)
        return false;
    if (!SetLayeredWindowAttributes(window, 0, 4, LWA_ALPHA)) {
        DestroyWindow(window);
        return false;
    }
    *shield = (SpaceViewerShield){ owner, viewport, window, false };
    return true;
}

void space_shield_lock(SpaceViewerShield *shield, bool locked)
{
    shield->locked = locked;
    space_shield_sync(shield);
}

void space_shield_sync(SpaceViewerShield *shield)
{
    RECT area;
    POINT start = {0};
    if (!shield->locked || !IsWindowVisible(shield->owner) || IsIconic(shield->owner) ||
        !IsWindowVisible(shield->viewport) || !GetClientRect(shield->viewport, &area) ||
        !ClientToScreen(shield->viewport, &start) || area.right <= 0 || area.bottom <= 0) {
        if (IsWindowVisible(shield->window)) ShowWindow(shield->window, SW_HIDE);
        return;
    }
    if (!SetWindowPos(shield->window, NULL, start.x, start.y, area.right, area.bottom,
        SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER))
        return;
    if (!IsWindowVisible(shield->window)) ShowWindow(shield->window, SW_SHOWNOACTIVATE);
    HWND previous = GetWindow(shield->owner, GW_HWNDPREV);
    if (previous != shield->window)
        SetWindowPos(shield->window, previous ? previous : HWND_TOP, 0, 0, 0, 0,
            SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOMOVE | SWP_NOSIZE);
    if (GetForegroundWindow() == shield->owner && GetFocus() != shield->viewport)
        SetFocus(shield->viewport);
}

void space_shield_free(SpaceViewerShield *shield)
{
    if (shield->window) DestroyWindow(shield->window);
    *shield = (SpaceViewerShield){0};
}
