#define COBJMACROS
#include "snapshot_picker.h"

#include <wincodec.h>
#include <windowsx.h>

RECT space_fit_snapshot(RECT area, SIZE source)
{
    const LONG width = area.right - area.left, height = area.bottom - area.top;
    if (width <= 0 || height <= 0 || source.cx <= 0 || source.cy <= 0)
        return (RECT){0};
    LONG w = width, h = (LONG)((int64_t)source.cy * width / source.cx);
    if (h > height) {
        h = height;
        w = (LONG)((int64_t)source.cx * height / source.cy);
    }
    if (!w) w = 1;
    if (!h) h = 1;
    const LONG left = area.left + (width - w) / 2, top = area.top + (height - h) / 2;
    return (RECT){ left, top, left + w, top + h };
}

bool space_map_snapshot(RECT area, SIZE source, POINT point, POINT *out)
{
    const RECT image = space_fit_snapshot(area, source);
    if (!PtInRect(&image, point))
        return false;
    *out = (POINT){
        (LONG)((int64_t)(point.x - image.left) * source.cx / (image.right - image.left)),
        (LONG)((int64_t)(point.y - image.top) * source.cy / (image.bottom - image.top))
    };
    return true;
}

static HBITMAP load_image(const wchar_t *path, SIZE size)
{
    if (size.cx <= 0 || size.cy <= 0 || size.cx > 8192 || size.cy > 8192 || (int64_t)size.cx * size.cy > 33554432)
        return NULL;
    IWICImagingFactory *factory = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICFormatConverter *pixels = NULL;
    HBITMAP bitmap = NULL;
    UINT width, height;
    if (FAILED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
        (void **)&factory)) || FAILED(IWICImagingFactory_CreateDecoderFromFilename(factory, path, NULL,
        GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder)) ||
        FAILED(IWICBitmapDecoder_GetFrame(decoder, 0, &frame)) ||
        FAILED(IWICBitmapFrameDecode_GetSize(frame, &width, &height)) || width != (UINT)size.cx || height != (UINT)size.cy ||
        FAILED(IWICImagingFactory_CreateFormatConverter(factory, &pixels)) ||
        FAILED(IWICFormatConverter_Initialize(pixels, (IWICBitmapSource *)frame, &GUID_WICPixelFormat32bppBGRA,
            WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeMedianCut)))
        goto finish;
    BITMAPINFO format = { .bmiHeader = { .biSize = sizeof(BITMAPINFOHEADER), .biWidth = size.cx,
        .biHeight = -size.cy, .biPlanes = 1, .biBitCount = 32, .biCompression = BI_RGB } };
    void *target = NULL;
    bitmap = CreateDIBSection(NULL, &format, DIB_RGB_COLORS, &target, NULL, 0);
    if (bitmap && (!target || FAILED(IWICFormatConverter_CopyPixels(pixels, NULL, width * 4, width * height * 4, target)))) {
        DeleteObject(bitmap);
        bitmap = NULL;
    }
finish:
    if (pixels) IWICFormatConverter_Release(pixels);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (decoder) IWICBitmapDecoder_Release(decoder);
    if (factory) IWICImagingFactory_Release(factory);
    return bitmap;
}

typedef struct {
    HBITMAP image;
    SIZE size;
    bool english, selected, accepted;
    HWND ok, cancel;
    POINT point;
} Picker;

static RECT view_area(HWND window)
{
    RECT area = {0};
    GetClientRect(window, &area);
    return (RECT){16, 16, area.right - 16, area.bottom - 60};
}

static void paint_picker(HWND window, const Picker *picker)
{
    PAINTSTRUCT paint;
    HDC dc = BeginPaint(window, &paint);
    RECT bounds;
    GetClientRect(window, &bounds);
    SetDCBrushColor(dc, RGB(24, 26, 29));
    FillRect(dc, &bounds, (HBRUSH)GetStockObject(DC_BRUSH));
    const RECT box = space_fit_snapshot(view_area(window), picker->size);
    HDC source = CreateCompatibleDC(dc);
    if (source) {
        HGDIOBJ previous = SelectObject(source, picker->image);
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, NULL);
        StretchBlt(dc, box.left, box.top, box.right - box.left, box.bottom - box.top,
            source, 0, 0, picker->size.cx, picker->size.cy, SRCCOPY);
        SelectObject(source, previous);
        DeleteDC(source);
    }
    if (picker->selected) {
        const int x = box.left + MulDiv(picker->point.x, box.right - box.left, picker->size.cx);
        const int y = box.top + MulDiv(picker->point.y, box.bottom - box.top, picker->size.cy);
        HPEN pen = CreatePen(PS_SOLID, 2, RGB(219, 225, 230));
        HGDIOBJ old_pen = SelectObject(dc, pen), old_brush = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
        Ellipse(dc, x - 8, y - 8, x + 8, y + 8);
        SelectObject(dc, old_brush);
        SelectObject(dc, old_pen);
        DeleteObject(pen);
    }
    EndPaint(window, &paint);
}

static LRESULT CALLBACK picker_window(HWND window, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_NCCREATE)
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)((const CREATESTRUCTW *)l)->lpCreateParams);
    Picker *picker = (Picker *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (!picker)
        return DefWindowProcW(window, message, w, l);
    switch (message) {
    case WM_CREATE:
        picker->ok = CreateWindowW(L"BUTTON", picker->english ? L"Confirm point" : L"确认位置",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            0, 0, 0, 0, window, (HMENU)(INT_PTR)IDOK, NULL, NULL);
        picker->cancel = CreateWindowW(L"BUTTON", picker->english ? L"Cancel" : L"取消",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 0, 0, window, (HMENU)(INT_PTR)IDCANCEL, NULL, NULL);
        if (!picker->ok || !picker->cancel) return -1;
        SendMessageW(picker->ok, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
        SendMessageW(picker->cancel, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
        EnableWindow(picker->ok, FALSE);
        return 0;
    case WM_SIZE:
        MoveWindow(picker->ok, LOWORD(l) - 248, HIWORD(l) - 45, 130, 32, TRUE);
        MoveWindow(picker->cancel, LOWORD(l) - 106, HIWORD(l) - 45, 90, 32, TRUE);
        InvalidateRect(window, NULL, FALSE);
        return 0;
    case WM_GETMINMAXINFO:
        ((MINMAXINFO *)l)->ptMinTrackSize = (POINT){420, 320};
        return 0;
    case WM_LBUTTONDOWN:
        if (space_map_snapshot(view_area(window), picker->size, (POINT){GET_X_LPARAM(l), GET_Y_LPARAM(l)}, &picker->point)) {
            picker->selected = true;
            EnableWindow(picker->ok, TRUE);
            InvalidateRect(window, NULL, FALSE);
        }
        return 0;
    case WM_KEYDOWN:
        if (w == VK_ESCAPE || w == VK_RETURN)
            return SendMessageW(window, WM_COMMAND, w == VK_ESCAPE ? IDCANCEL : IDOK, 0);
        break;
    case WM_COMMAND:
        if (LOWORD(w) == IDCANCEL || (LOWORD(w) == IDOK && picker->selected)) {
            picker->accepted = LOWORD(w) == IDOK;
            DestroyWindow(window);
            return 0;
        }
        break;
    case WM_PAINT: paint_picker(window, picker); return 0;
    case WM_CLOSE: DestroyWindow(window); return 0;
    }
    return DefWindowProcW(window, message, w, l);
}

bool space_pick_snapshot(HWND owner, const wchar_t *path, SIZE expected, bool english, POINT *out)
{
    Picker picker = { .size = expected, .english = english, .image = load_image(path, expected) };
    if (!picker.image)
        return false;
    const wchar_t name[] = L"RobloxSpaceSnapshotPicker";
    const HINSTANCE instance = GetModuleHandleW(NULL);
    const WNDCLASSW type = { .lpfnWndProc = picker_window, .hInstance = instance,
        .hCursor = LoadCursorW(NULL, IDC_ARROW), .lpszClassName = name };
    MONITORINFO monitor = { .cbSize = sizeof(monitor) };
    if ((!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) ||
        !GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &monitor)) {
        DeleteObject(picker.image);
        return false;
    }
    const RECT area = monitor.rcWork;
    const LONG width = area.right - area.left, height = area.bottom - area.top;
    const LONG w = width < 880 ? width : 880, h = height < 680 ? height : 680;
    HWND window = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, name,
        english ? L"Select a point on the screenshot" : L"在截图上选择点击位置",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN,
        area.left + (area.right - area.left - w) / 2, area.top + (area.bottom - area.top - h) / 2,
        w, h, owner, NULL, instance, &picker);
    if (window) {
        const bool was_enabled = IsWindowEnabled(owner);
        if (was_enabled) EnableWindow(owner, FALSE);
        ShowWindow(window, SW_SHOW);
        MSG message;
        while (IsWindow(window)) {
            const BOOL next = GetMessageW(&message, NULL, 0, 0);
            if (next <= 0) {
                if (!next) PostQuitMessage((int)message.wParam);
                break;
            }
            if (!IsDialogMessageW(window, &message)) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        }
        if (IsWindow(window)) DestroyWindow(window);
        if (was_enabled && IsWindow(owner)) {
            EnableWindow(owner, TRUE);
            SetActiveWindow(owner);
        }
    }
    DeleteObject(picker.image);
    if (picker.accepted) *out = picker.point;
    return picker.accepted;
}
