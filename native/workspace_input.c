#define COBJMACROS
#include "workspace_input.h"

#include <wincodec.h>
#include <stdlib.h>

static bool valid_size(SIZE size)
{
    return size.cx > 0 && size.cy > 0 && size.cx <= 8192 && size.cy <= 8192 &&
        (uint64_t)size.cx * (uint64_t)size.cy <= 33554432;
}

bool space_game_valid(const SpaceGameWindow *game)
{
    return game->window && game->pid && game->size.cx > 0 && game->size.cy > 0;
}

static bool owned_window(const SpaceGameWindow *game)
{
    DWORD pid;
    return space_game_valid(game) && IsWindowVisible(game->window) && !IsIconic(game->window) &&
        GetWindowThreadProcessId(game->window, &pid) && pid == game->pid &&
        game->started && space_process_start(pid) == game->started;
}

static bool client_bounds(const SpaceGameWindow *game, RECT *out)
{
    RECT client;
    POINT origin = {0};
    if (!GetClientRect(game->window, &client) || client.right - client.left != game->size.cx ||
        client.bottom - client.top != game->size.cy || !ClientToScreen(game->window, &origin))
        return false;
    *out = (RECT){ origin.x, origin.y, origin.x + game->size.cx, origin.y + game->size.cy };
    return true;
}

static bool game_owns_point(const SpaceGameWindow *game, POINT point)
{
    DWORD pid = 0;
    return GetWindowThreadProcessId(WindowFromPoint(point), &pid) && pid == game->pid;
}

static bool encode_png(HBITMAP bitmap, SpaceBytes *out)
{
    IWICImagingFactory *factory = NULL;
    IWICBitmap *pixels = NULL;
    IStream *stream = NULL;
    IWICBitmapEncoder *encoder = NULL;
    IWICBitmapFrameEncode *frame = NULL;
    char *buffer = NULL;
    bool ok = false;
    if (FAILED(CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
        &IID_IWICImagingFactory, (void **)&factory)) ||
        FAILED(IWICImagingFactory_CreateBitmapFromHBITMAP(factory, bitmap, NULL, WICBitmapIgnoreAlpha, &pixels)) ||
        FAILED(CreateStreamOnHGlobal(NULL, TRUE, &stream)) ||
        FAILED(IWICImagingFactory_CreateEncoder(factory, &GUID_ContainerFormatPng, NULL, &encoder)) ||
        FAILED(IWICBitmapEncoder_Initialize(encoder, stream, WICBitmapEncoderNoCache)) ||
        FAILED(IWICBitmapEncoder_CreateNewFrame(encoder, &frame, NULL)) ||
        FAILED(IWICBitmapFrameEncode_Initialize(frame, NULL)) ||
        FAILED(IWICBitmapFrameEncode_WriteSource(frame, (IWICBitmapSource *)pixels, NULL)) ||
        FAILED(IWICBitmapFrameEncode_Commit(frame)) || FAILED(IWICBitmapEncoder_Commit(encoder)))
        goto finish;
    STATSTG size;
    if (FAILED(IStream_Stat(stream, &size, STATFLAG_NONAME)) ||
        !size.cbSize.QuadPart || size.cbSize.QuadPart > 128 * 1024 * 1024)
        goto finish;
    const ULONG length = size.cbSize.LowPart;
    buffer = malloc(length);
    ULONG read = 0;
    if (!buffer || FAILED(IStream_Seek(stream, (LARGE_INTEGER){0}, STREAM_SEEK_SET, NULL)) ||
        FAILED(IStream_Read(stream, buffer, length, &read)) || read != length)
        goto finish;
    *out = (SpaceBytes){ buffer, read };
    buffer = NULL;
    ok = true;
finish:
    free(buffer);
    if (frame) IWICBitmapFrameEncode_Release(frame);
    if (encoder) IWICBitmapEncoder_Release(encoder);
    if (stream) IStream_Release(stream);
    if (pixels) IWICBitmap_Release(pixels);
    if (factory) IWICImagingFactory_Release(factory);
    return ok;
}

SpaceGameWindow space_game_window(DWORD pid, SpaceTime started)
{
    HWND window = space_main_window(pid);
    RECT rect;
    if (!window || IsIconic(window) || !GetClientRect(window, &rect))
        return (SpaceGameWindow){0};
    return (SpaceGameWindow){ window, pid, started, { rect.right - rect.left, rect.bottom - rect.top } };
}

static bool identify_game(void *context, DWORD pid)
{
    DWORD *candidate = context;
    if (*candidate) {
        *candidate = 0;
        return false;
    }
    *candidate = pid;
    return true;
}

SpaceGameWindow space_current_game(DWORD session)
{
    DWORD pid = 0;
    if (!space_each_process(L"RobloxPlayerBeta.exe", &session, identify_game, &pid) || !pid)
        return (SpaceGameWindow){0};
    const SpaceTime started = space_process_start(pid);
    return started ? space_game_window(pid, started) : (SpaceGameWindow){0};
}

bool space_same_game(const SpaceGameWindow *left, const SpaceGameWindow *right)
{
    return space_game_valid(left) && space_game_valid(right) && left->window == right->window &&
        left->pid == right->pid && left->started == right->started &&
        left->size.cx == right->size.cx && left->size.cy == right->size.cy;
}

bool space_allows_point(SIZE source, SIZE current, POINT point)
{
    return valid_size(source) && source.cx == current.cx && source.cy == current.cy &&
        point.x >= 0 && point.y >= 0 && point.x < current.cx && point.y < current.cy;
}

bool space_capture_png(const SpaceGameWindow *game, SpaceBytes *out)
{
    *out = (SpaceBytes){0};
    RECT area;
    if (!space_workspace_session() || !owned_window(game) || GetForegroundWindow() != game->window ||
        !valid_size(game->size) || !client_bounds(game, &area))
        return false;
    const LONG x = GetSystemMetrics(SM_XVIRTUALSCREEN), y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const RECT desktop = { x, y, x + GetSystemMetrics(SM_CXVIRTUALSCREEN), y + GetSystemMetrics(SM_CYVIRTUALSCREEN) };
    if (!PtInRect(&desktop, (POINT){ area.left, area.top }) ||
        !PtInRect(&desktop, (POINT){ area.right - 1, area.bottom - 1 }) ||
        !game_owns_point(game, (POINT){ area.left + game->size.cx / 2, area.top + game->size.cy / 2 }))
        return false;

    HDC screen = GetDC(NULL);
    HDC image = screen ? CreateCompatibleDC(screen) : NULL;
    BITMAPINFO format = {0};
    format.bmiHeader.biSize = sizeof(format.bmiHeader);
    format.bmiHeader.biWidth = game->size.cx;
    format.bmiHeader.biHeight = -game->size.cy;
    format.bmiHeader.biPlanes = 1;
    format.bmiHeader.biBitCount = 32;
    format.bmiHeader.biCompression = BI_RGB;
    void *bits = NULL;
    HBITMAP bitmap = image ? CreateDIBSection(image, &format, DIB_RGB_COLORS, &bits, NULL, 0) : NULL;
    bool ok = false;
    if (bitmap && bits) {
        HGDIOBJ original = SelectObject(image, bitmap);
        if (original && original != HGDI_ERROR) {
            const bool captured = BitBlt(image, 0, 0, game->size.cx, game->size.cy, screen,
                area.left, area.top, SRCCOPY | CAPTUREBLT);
            SelectObject(image, original);
            RECT current;
            if (captured && owned_window(game) && GetForegroundWindow() == game->window &&
                client_bounds(game, &current) && EqualRect(&current, &area))
                ok = encode_png(bitmap, out);
        }
        DeleteObject(bitmap);
    }
    if (image) DeleteDC(image);
    if (screen) ReleaseDC(NULL, screen);
    return ok;
}

bool space_click_stop(SpaceClick *click, const SpacePointerBackend *pointer)
{
    click->moved = false;
    click->due = 0;
    if (click->down && pointer->left(pointer->context, false))
        click->down = false;
    return !click->down;
}

SpaceClickEvent space_click_tick(SpaceClick *click, uint64_t now, bool allowed, const SpacePointerBackend *pointer)
{
    if (!allowed) {
        space_click_stop(click, pointer);
        return SPACE_CLICK_IDLE;
    }
    if (click->down) {
        if (now < click->step) return SPACE_CLICK_IDLE;
        if (!pointer->left(pointer->context, false)) return SPACE_CLICK_UNAVAILABLE;
        click->down = false;
        return SPACE_CLICK_SENT;
    }
    if (click->moved) {
        if (now < click->step) return SPACE_CLICK_IDLE;
        click->moved = false;
        if (!pointer->verify(pointer->context) || !pointer->left(pointer->context, true)) {
            click->due = now + 120;
            return SPACE_CLICK_UNAVAILABLE;
        }
        click->down = true;
        click->step = now + 100;
        return SPACE_CLICK_IDLE;
    }
    if (now < click->due) return SPACE_CLICK_IDLE;
    if (!pointer->move(pointer->context)) {
        click->due = now + 120;
        return SPACE_CLICK_UNAVAILABLE;
    }
    click->due = now + 1000;
    click->moved = true;
    click->step = now + 50;
    return SPACE_CLICK_IDLE;
}

static bool pointer_point(const SpacePointer *pointer, POINT *out)
{
    RECT area;
    if (!space_workspace_session() || !owned_window(&pointer->game) ||
        GetForegroundWindow() != pointer->game.window || !GetClientRect(pointer->game.window, &area) ||
        !space_allows_point(pointer->game.size, (SIZE){area.right, area.bottom}, pointer->point))
        return false;
    *out = pointer->point;
    return ClientToScreen(pointer->game.window, out) && game_owns_point(&pointer->game, *out);
}

static bool pointer_move(void* context)
{
    SpacePointer* pointer = context;
    if (!space_workspace_session() || !owned_window(&pointer->game))
        return false;
    if (GetForegroundWindow() != pointer->game.window)
        SetForegroundWindow(pointer->game.window);
    RECT area;
    if (!GetClientRect(pointer->game.window, &area) ||
        !space_allows_point(pointer->game.size, (SIZE) { area.right, area.bottom }, pointer->point))
        return false;
    POINT target = pointer->point;
    if (!ClientToScreen(pointer->game.window, &target))
        return false;
    pointer->expected = target;
    return SetCursorPos(target.x, target.y) != FALSE;
}

static bool pointer_verify(void* context)
{
    SpacePointer* pointer = context;
    POINT actual, target;
    if (space_workspace_session() && owned_window(&pointer->game) &&
        GetForegroundWindow() != pointer->game.window)
        SetForegroundWindow(pointer->game.window);
    if (!pointer_point(pointer, &target))
        return false;
    if (!GetCursorPos(&actual) || actual.x != target.x || actual.y != target.y) {
        SetCursorPos(target.x, target.y);
        if (!GetCursorPos(&actual))
            return false;
    }
    pointer->expected = target;
    const LONG dx = actual.x - target.x, dy = actual.y - target.y;
    return dx >= -2 && dx <= 2 && dy >= -2 && dy <= 2;
}

static bool pointer_left(void *context, bool down)
{
    const SpacePointer *pointer = context;
    if (!space_workspace_session() || (down && !owned_window(&pointer->game)))
        return false;
    INPUT input = { .type = INPUT_MOUSE };
    input.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
    return SendInput(1, &input, sizeof(input)) == 1;
}

SpacePointerBackend space_pointer_backend(SpacePointer *pointer)
{
    return (SpacePointerBackend){ pointer, pointer_move, pointer_verify, pointer_left };
}
