#include "app_log.h"
#include "build_identity.h"
#include "host_channel.h"
#include "host_lifecycle.h"
#include "mobile_alerts.h"
#include "restart_budget.h"
#include "snapshot_picker.h"
#include "viewer.h"
#include "viewer_shield.h"

#include <dwmapi.h>
#include <roapi.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { TRAY_EVENT = WM_APP + 1, START_EVENT, SHOW_EVENT };
enum { ID_START = 100, ID_MONITOR, ID_PICK, ID_CLICK, ID_KEYBOARD, ID_LANGUAGE, ID_SETUP,
    ID_SHOW, ID_KEEP_DUO, ID_EXIT, ID_ABOUT, ID_PHONE, ID_TEST_ALERT };

static const wchar_t window_class[] = L"RobloxSpaceNativeHost";
static const wchar_t version_label[] = L"v" SPACE_PRODUCT_VERSION_W;
static const COLORREF background = RGB(23,24,27), panel = RGB(16,17,19),
    dock_surface = RGB(28,30,34), surface = RGB(37,39,44), foreground = RGB(238,239,242), muted = RGB(161,166,177),
    border = RGB(55,59,66), accent = RGB(228,232,240), disabled = RGB(126,131,143),
    green = RGB(140,191,164), amber = RGB(216,177,118);

typedef struct {
    HWND window, heading, version, subheading, viewport, footer, credit, language, phone, phone_status, buttons[6];
    HBRUSH brush, panel_brush, dock_brush;
    HFONT base_font, title_font, small_font, view_font;
    HICON icon;
    UINT dpi;
    RECT frame, dock;
    COLORREF state_color;
    SpacePath root, local, shared, pairing, viewer_profile, viewer_program, log_path, settings_path, point_path;
    POINT saved_point;
    SIZE saved_size;
    uint64_t next_restore;
    bool has_saved_point;
    SpaceLifecycle life;
    SpaceChannel channel;
    SpaceClickControl click;
    SpaceRestartBudget viewer_retries;
    SpaceViewer viewer;
    SpaceViewerShield shield;
    SpaceLog log;
    SpaceRelay *relay;
    SpaceBytes status;
    DWORD session, worker_pid;
    char point[SPACE_ID_CAPACITY];
    SpacePointLoss point_loss;
    char monitor_status[40];
    DWORD monitor_attempts;
    char last_disconnect[SPACE_ID_CAPACITY];
    wchar_t detail[384];
    uint64_t startup_deadline, close_deadline, alerts_deadline, viewer_deadline, next_viewer, next_worker_state, next_status, next_heartbeat;
    SpaceTime point_deadline, started;
    SpaceExit exit_mode;
    bool preview, english, tray, hotkey, opening, ready, streaming, closing, cleanup_retry;
    bool viewer_unavailable, worker_recovering, worker_unavailable, selecting, waiting_off;
    bool heartbeat_write_failed, click_heartbeat_lost, click_point_paused;
} Host;

static const wchar_t *tr(const Host *host, const wchar_t *chinese, const wchar_t *english)
{
    return host->english ? english : chinese;
}

static int px(const Host *host, int value) { return MulDiv(value, (int)host->dpi, 96); }

static const wchar_t *heading_label(const Host *host) { return tr(host, L"Roblox 空间", L"Roblox Space"); }

static int text_width(HDC dc, HFONT font, const wchar_t *text)
{
    const HGDIOBJ old = font ? SelectObject(dc, font) : NULL;
    RECT bounds = {0};
    DrawTextW(dc, text, -1, &bounds, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
    if (old) SelectObject(dc, old);
    return bounds.right - bounds.left;
}

static bool on_battery(void)
{
    SYSTEM_POWER_STATUS power;
    return GetSystemPowerStatus(&power) && !power.ACLineStatus && power.BatteryFlag != 255 &&
        !(power.BatteryFlag & 128);
}

static void label(HWND control, const wchar_t *value)
{
    wchar_t current[384];
    GetWindowTextW(control, current, sizeof(current) / sizeof(current[0]));
    if (wcscmp(current, value)) SetWindowTextW(control, value);
}

static void detail(Host *host, const wchar_t *text)
{
    wcsncpy_s(host->detail, sizeof(host->detail) / sizeof(host->detail[0]), text, _TRUNCATE);
}

static bool field_is(const Host *host, const char *key, const char *text)
{
    return host->status.data && space_field_equal(space_field(host->status.data, key), text);
}

static bool point_is_current(const Host* host)
{
    return host->point[0] && field_is(host, "pointConfirmed", "True") &&
        field_is(host, "pointConfirmationId", host->point);
}

static void save_point(Host* host, POINT point, SIZE size)
{
    host->saved_point = point;
    host->saved_size = size;
    host->has_saved_point = true;
    if (host->preview || !host->point_path.text[0]) return;
    char record[128];
    const int length = snprintf(record, sizeof(record), "x=%ld\ny=%ld\nwidth=%ld\nheight=%ld",
        point.x, point.y, size.cx, size.cy);
    if (length > 0 && length < (int)sizeof(record))
        space_publish(host->point_path.text, record, (size_t)length);
}

static void load_saved_point(Host* host)
{
    SpaceBytes data;
    if (host->preview || !host->point_path.text[0] || !space_read_state(host->point_path.text, 256, &data))
        return;
    DWORD x = 0, y = 0, w = 0, h = 0;
    if (space_field_dword(space_field(data.data, "x"), &x) &&
        space_field_dword(space_field(data.data, "y"), &y) &&
        space_field_dword(space_field(data.data, "width"), &w) &&
        space_field_dword(space_field(data.data, "height"), &h) &&
        w > 0 && w <= 8192 && h > 0 && h <= 8192 && x < w && y < h) {
        host->saved_point = (POINT){ (LONG)x, (LONG)y };
        host->saved_size = (SIZE){ (LONG)w, (LONG)h };
        host->has_saved_point = true;
    }
    space_bytes_free(&data);
}

static void add_tray(Host *host)
{
    if (host->tray || host->preview) return;
    NOTIFYICONDATAW tray = { .cbSize = sizeof(tray), .hWnd = host->window, .uID = 1,
        .uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP, .uCallbackMessage = TRAY_EVENT, .hIcon = host->icon };
    wcscpy_s(tray.szTip, sizeof(tray.szTip) / sizeof(tray.szTip[0]), L"Roblox Space");
    host->tray = Shell_NotifyIconW(NIM_ADD, &tray);
}

static void remove_tray(Host *host)
{
    if (!host->tray) return;
    NOTIFYICONDATAW tray = { .cbSize = sizeof(tray), .hWnd = host->window, .uID = 1 };
    Shell_NotifyIconW(NIM_DELETE, &tray);
    host->tray = false;
}

static void desktop_notice(Host *host, const wchar_t *message)
{
    if (!host->tray) return;
    NOTIFYICONDATAW tray = { .cbSize = sizeof(tray), .hWnd = host->window, .uID = 1, .uFlags = NIF_INFO,
        .dwInfoFlags = NIIF_INFO };
    wcscpy_s(tray.szInfoTitle, sizeof(tray.szInfoTitle) / sizeof(tray.szInfoTitle[0]), L"Roblox Space");
    wcsncpy_s(tray.szInfo, sizeof(tray.szInfo) / sizeof(tray.szInfo[0]), message, _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &tray);
}

static void configure_fonts(Host *host)
{
    HFONT old_base = host->base_font, old_title = host->title_font, old_small = host->small_font;
    HFONT old_view = host->view_font;
    host->base_font = CreateFontW(-px(host, 14), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    host->title_font = CreateFontW(-px(host, 23), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    host->view_font = CreateFontW(-px(host, 19), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    host->small_font = CreateFontW(-px(host, 12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    for (size_t i = 0; i < sizeof(host->buttons) / sizeof(host->buttons[0]); ++i)
        SendMessageW(host->buttons[i], WM_SETFONT, (WPARAM)host->base_font, TRUE);
    SendMessageW(host->language, WM_SETFONT, (WPARAM)host->base_font, TRUE);
    SendMessageW(host->phone, WM_SETFONT, (WPARAM)host->base_font, TRUE);
    SendMessageW(host->phone_status, WM_SETFONT, (WPARAM)host->small_font, TRUE);
    SendMessageW(host->heading, WM_SETFONT, (WPARAM)host->title_font, TRUE);
    SendMessageW(host->version, WM_SETFONT, (WPARAM)host->small_font, TRUE);
    SendMessageW(host->viewport, WM_SETFONT, (WPARAM)host->view_font, TRUE);
    SendMessageW(host->subheading, WM_SETFONT, (WPARAM)host->small_font, TRUE);
    SendMessageW(host->footer, WM_SETFONT, (WPARAM)host->small_font, TRUE);
    SendMessageW(host->credit, WM_SETFONT, (WPARAM)host->small_font, TRUE);
    if (old_base) DeleteObject(old_base);
    if (old_title) DeleteObject(old_title);
    if (old_small) DeleteObject(old_small);
    if (old_view) DeleteObject(old_view);
}

/* Coordinates are relative to the viewing area, also used by its owner draw. */
static int view_center_y(const Host *host, int height)
{
    return height / 2 - px(host, 14);
}

static void layout(Host *host)
{
    RECT client;
    if (!host->viewport || IsIconic(host->window) || !GetClientRect(host->window, &client))
        return;
    const int margin = px(host, 24), right = client.right - margin, width = right - margin;
    const int head_x = margin + px(host, 52);
    const int gap = px(host, 8), setup_x = right - px(host, 295);
    int title_text = px(host, 12 * (int)wcslen(heading_label(host)));
    int version_text = px(host, 8 * (int)wcslen(version_label));
    HDC dc = GetDC(host->window);
    if (dc) {
        title_text = text_width(dc, host->title_font, heading_label(host));
        version_text = text_width(dc, host->small_font, version_label);
        ReleaseDC(host->window, dc);
    }
    const int available = setup_x - head_x - 2 * gap;
    const int header_room = available > 0 ? available : 0;
    const int version_wanted = version_text + px(host, 24);
    const int version_width = version_wanted < header_room ? version_wanted : header_room;
    const int title_wanted = title_text + px(host, 2), title_room = header_room - version_width;
    const int title_width = title_wanted < title_room ? title_wanted : title_room;
    MoveWindow(host->heading, head_x, px(host, 15), title_width, px(host, 29), TRUE);
    MoveWindow(host->version, head_x + title_width + gap, px(host, 18), version_width, px(host, 23), TRUE);
    MoveWindow(host->subheading, head_x + px(host, 13), px(host, 45), px(host, 220), px(host, 17), TRUE);
    MoveWindow(host->language, right - px(host, 88), px(host, 24), px(host, 88), px(host, 32), TRUE);
    MoveWindow(host->phone, right - px(host, 195), px(host, 24), px(host, 99), px(host, 32), TRUE);
    MoveWindow(host->buttons[5], setup_x, px(host, 24), px(host, 92), px(host, 32), TRUE);
    host->dock = (RECT){margin, client.bottom - px(host, 114), right, client.bottom - px(host, 12)};
    const int inset = px(host, 12), dock_x = margin + inset, dock_right = right - inset;
    MoveWindow(host->phone_status, dock_x, host->dock.top + px(host, 77), width - 2 * inset - px(host, 177), px(host, 17), TRUE);
    MoveWindow(host->footer, dock_x, host->dock.top + px(host, 54), width - 2 * inset, px(host, 17), TRUE);
    MoveWindow(host->credit, dock_right - px(host, 170), host->dock.top + px(host, 77), px(host, 170), px(host, 17), TRUE);

    host->frame = (RECT){margin, px(host, 76), right, host->dock.top - px(host, 12)};
    RECT bounds = host->frame;
    InflateRect(&bounds, -px(host, 1), -px(host, 1));
    const RECT fitted = host->streaming ? space_fit_snapshot(bounds, (SIZE){16, 9}) : bounds;
    MoveWindow(host->viewport, fitted.left, fitted.top, fitted.right - fitted.left,
        fitted.bottom - fitted.top, TRUE);

    const int button_widths[] = {112, 120, 112, 134, 100};
    int next = dock_x;
    for (int i = host->streaming ? 0 : 1; i < 5; ++i) {
        const int item_width = px(host, button_widths[i]);
        MoveWindow(host->buttons[i], next, host->dock.top + px(host, 10), item_width, px(host, 36), TRUE);
        next += item_width + px(host, 8);
    }
    if (!host->streaming) {
        const int center_x = (bounds.left + bounds.right) / 2;
        const int center_y = bounds.top + view_center_y(host, bounds.bottom - bounds.top);
        MoveWindow(host->buttons[0], center_x - px(host, 76), center_y + px(host, 30),
            px(host, 152), px(host, 38), TRUE);
    }
    SetWindowPos(host->buttons[0], HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    space_viewer_resize(&host->viewer);
    space_shield_sync(&host->shield);
    RedrawWindow(host->window, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_NOCHILDREN);
}

static const wchar_t *reconnect_hint(const Host *host)
{
    static const struct {
        const char *status;
        const wchar_t *chinese, *english;
    } hints[] = {
        {"pending", L"已检测到掉线，等待重连…", L"Game disconnected. Waiting to reconnect…"},
        {"offline", L"等待 Roblox 网络恢复…", L"Waiting for Roblox to be reachable…"},
        {"retrying", L"已请求重新进入游戏…", L"Reopening the game…"},
        {"launch-failed", L"无法打开 Roblox。", L"Could not open Roblox."},
        {"timed-out", L"加入游戏超时。", L"Joining the game timed out."},
        {"missing-place", L"找不到重连目标，请手动进入游戏。", L"No reconnect target. Open the game manually."},
        {"blocked", L"游戏拒绝连接，需要手动处理。", L"The game rejected the connection. Manual action is needed."},
    };
    const SpaceField status = space_field(host->status.data ? host->status.data : "", "monitorStatus");
    for (size_t i = 0; i < sizeof(hints) / sizeof(hints[0]); ++i)
        if (space_field_equal(status, hints[i].status))
            return tr(host, hints[i].chinese, hints[i].english);
    return L"";
}

static void update_labels(Host *host)
{
    if (!host->heading) return;
    const bool streaming = space_viewer_window(&host->viewer) != NULL;
    if (streaming != host->streaming) {
        host->streaming = streaming;
        layout(host);
    }
    const bool available = host->status.data && host->ready && !host->closing &&
        !host->channel.id[0] && !host->selecting;
    const bool monitoring = field_is(host, "monitoring", "True");
    const bool connected = field_is(host, "connected", "True");
    const bool clicking = field_is(host, "clicking", "True");
    label(host->window, tr(host, L"Roblox 独立空间", L"Roblox Space"));
    label(host->heading, heading_label(host));
    label(host->version, version_label);
    label(host->subheading, host->worker_recovering ? tr(host, L"正在恢复监测…", L"Restoring monitor…") :
        host->worker_unavailable ? tr(host, L"监测已停止", L"Monitor stopped") :
        connected ? tr(host, L"游戏已连接", L"Game connected") :
        host->ready ? tr(host, L"空间已就绪", L"Workspace ready") :
        host->opening ? tr(host, L"正在启动空间…", L"Starting workspace…") :
        tr(host, L"空间未连接", L"Workspace disconnected"));
    const COLORREF state_color = host->worker_unavailable || host->worker_recovering || host->viewer_unavailable ?
        amber : connected || host->ready ? green : host->opening ? accent : disabled;
    if (host->state_color != state_color) {
        host->state_color = state_color;
        const RECT dot = {px(host, 74), px(host, 45), px(host, 87), px(host, 62)};
        InvalidateRect(host->window, &dot, TRUE);
    }
    label(host->viewport, streaming ? L"" : host->opening ?
        tr(host, L"正在连接画面…", L"Connecting the view…") :
        host->session ? tr(host, L"画面连接已中断", L"Stream disconnected") :
        tr(host, L"空间画面", L"Workspace view"));
    label(host->language, tr(host, L"English", L"简体中文"));
    label(host->phone, tr(host, L"手机通知", L"Phone alerts"));
    wchar_t phone_status[216] = L"";
    if (host->relay)
        space_relay_status(host->relay, space_utc_now(), host->english, phone_status, sizeof(phone_status) / sizeof(phone_status[0]));
    label(host->phone_status, phone_status);
    label(host->buttons[0], streaming || host->session ? tr(host, L"恢复画面", L"Restore view") :
        tr(host, L"启动空间", L"Start space"));
    label(host->buttons[1], monitoring ? tr(host, L"停止监测", L"Stop monitor") : tr(host, L"开始监测", L"Start monitor"));
    label(host->buttons[2], tr(host, L"截图选点", L"Select point"));
    label(host->buttons[3], clicking || host->click.desired ? tr(host, L"停止点击 · F6", L"Stop clicks · F6") :
        tr(host, L"自动点击 · F6", L"Auto click · F6"));
    label(host->buttons[4], tr(host, L"键盘输入", L"Keyboard"));
    label(host->buttons[5], tr(host, L"首次配置", L"First setup"));
    label(host->credit, tr(host, L"由 ChatGPT 完全制作", L"Made entirely by ChatGPT"));
    EnableWindow(host->buttons[0], !host->opening && !host->closing && !host->cleanup_retry);
    EnableWindow(host->buttons[1], available);
    EnableWindow(host->buttons[2], available && streaming);
    EnableWindow(host->buttons[3], !host->closing && (host->click.locked || clicking ||
        (available && streaming && point_is_current(host))));
    EnableWindow(host->buttons[4], streaming && !host->click.locked);
    EnableWindow(host->buttons[5], !space_lifecycle_running(&host->life) && !host->preview);
    const wchar_t *text = host->detail;
    const wchar_t *reconnect = reconnect_hint(host);
    if (!text[0]) {
        if (host->worker_unavailable) text = tr(host, L"监测恢复失败，请退出后重新打开空间。", L"Monitor recovery failed. Close and reopen Roblox Space.");
        else if (host->worker_recovering) text = tr(host, L"正在重新启动监测器。", L"Restarting the monitor.");
        else if (host->viewer_unavailable) text = tr(host, L"画面连接失败，请选择「恢复画面」。", L"Could not connect. Select Restore view.");
        else if (*reconnect) text = reconnect;
        else if (field_is(host, "clickHeartbeatLost", "True"))
            text = tr(host, L"主窗口心跳超时，点击已停止。按 F6 重新开启。", L"Clicking stopped after a heartbeat timeout. Press F6 to resume.");
        else if (host->point_loss == SPACE_POINT_PLACE_CHANGED)
            text = tr(host, L"已进入不同的游戏地点，请重新截图选点。", L"The game location changed. Select a new point.");
        else if (host->point_loss == SPACE_POINT_PLAYER_CHANGED)
            text = tr(host, L"Roblox 客户端已更换，请重新截图选点。", L"The Roblox client changed. Select a new point.");
        else if (field_is(host, "pointPaused", "True"))
            text = tr(host, L"选点已保留，等待游戏窗口恢复原尺寸。", L"Point saved. Waiting for the original game window and size.");
        else if (clicking) text = tr(host, L"自动点击 · 每秒一次", L"Automatic clicks · once per second");
        else if (point_is_current(host)) text = tr(host, L"位置已确认，按 F6 开启点击", L"Point confirmed. Press F6 to start clicking.");
        else if (host->ready) text = tr(host, L"进入游戏后可截图选点", L"Open a game before selecting a point.");
        else if (host->opening) text = tr(host, L"正在准备画面和监测…", L"Preparing the stream and monitor…");
    }
    label(host->footer, text);
}

static void start(Host *host)
{
    if (host->preview || host->opening || host->closing || host->cleanup_retry)
        return;
    detail(host, L"");
    if (space_lifecycle_running(&host->life) && host->session) {
        if (space_viewer_window(&host->viewer)) {
            space_viewer_focus(&host->viewer, host->click.locked);
        } else if (space_viewer_terminate(&host->viewer)) {
            host->viewer_unavailable = false;
            host->viewer_retries = (SpaceRestartBudget){0};
            host->viewer_deadline = host->next_viewer = 0;
        }
        return;
    }
    if (on_battery()) {
        detail(host, tr(host, L"请接上电源后启动空间。", L"Connect AC power before starting the workspace."));
        return;
    }
    if (!space_paired_profile(host->pairing.text) || !space_prepare_viewer(host->pairing.text, host->viewer_profile.text)) {
        detail(host, tr(host, L"请在「首次配置」完成 Moonlight 配对。", L"Pair Moonlight in First Setup."));
        return;
    }
    space_channel_click(&host->channel, &host->click, false);
    if (!space_lifecycle_start(&host->life, host->root.text, false)) {
        detail(host, tr(host, L"无法启动工作区管理程序。", L"Could not start the workspace manager."));
        return;
    }
    host->opening = true;
    host->ready = host->worker_recovering = host->worker_unavailable = host->viewer_unavailable = false;
    host->session = host->worker_pid = 0;
    host->next_worker_state = host->next_viewer = host->viewer_deadline = host->next_heartbeat = 0;
    host->heartbeat_write_failed = host->click_heartbeat_lost = false;
    host->click_point_paused = false;
    host->viewer_retries = (SpaceRestartBudget){0};
    host->point[0] = '\0';
    host->point_loss = SPACE_POINT_KEPT;
    host->startup_deadline = GetTickCount64() + 115000;
    space_log_write(&host->log, "workspace start requested");
}

static void restore_viewer(Host *host, uint64_t now)
{
    if (!host->session || host->viewer_unavailable || now < host->next_viewer)
        return;
    host->next_viewer = now + 150;
    if (space_viewer_window(&host->viewer) && space_viewer_attach(&host->viewer, host->viewport))
        return;
    if (space_viewer_alive(&host->viewer)) {
        if (space_viewer_attach(&host->viewer, host->viewport)) {
            host->viewer_retries = (SpaceRestartBudget){0};
            host->viewer_deadline = 0;
            space_log_write(&host->log, "Moonlight view attached");
            layout(host);
            space_viewer_focus(&host->viewer, host->click.locked);
        } else {
            if (!host->viewer_deadline) host->viewer_deadline = now + 12000;
            if (now >= host->viewer_deadline && !space_viewer_terminate(&host->viewer))
                host->viewer_unavailable = true;
        }
        return;
    }
    if (host->viewer_retries.attempts >= 3) {
        host->viewer_unavailable = true;
        space_log_write(&host->log, "Moonlight view unavailable after three attempts");
    } else if (space_restart_take(&host->viewer_retries, now, 3, 1250)) {
        char event[64];
        snprintf(event, sizeof(event), "Moonlight start attempt %u", host->viewer_retries.attempts);
        space_log_write(&host->log, event);
        host->viewer_deadline = now + 12000;
        if (!space_viewer_start(&host->viewer, host->viewer_program.text, host->viewer_profile.text))
            space_log_write(&host->log, "Moonlight could not be started");
    }
}

static void worker_state(Host *host)
{
    SpaceMessage message;
    if (!space_lifecycle_message(&host->life, L"space-components-ready-", &message))
        return;
    const DWORD pid = message.ok && !strcmp(message.action, "components-ready") ? message.worker_pid : 0;
    if (host->worker_pid && pid != host->worker_pid) {
        space_channel_cancel(&host->channel);
        host->click = (SpaceClickControl){0};
        host->selecting = host->waiting_off = false;
        host->click_point_paused = false;
        host->point[0] = host->monitor_status[0] = '\0';
        host->point_loss = SPACE_POINT_KEPT;
    }
    const bool recovering = !strcmp(message.action, "monitor-recovering");
    const bool unavailable = !strcmp(message.action, "monitor-unavailable");
    if (recovering && !host->worker_recovering) space_log_write(&host->log, "monitor process exited; restarting");
    if (unavailable && !host->worker_unavailable) space_log_write(&host->log, "monitor restart limit reached");
    if (pid && (host->worker_recovering || (host->worker_pid && pid != host->worker_pid)))
        space_log_write(&host->log, "monitor process recovered");
    host->worker_pid = pid;
    host->worker_recovering = recovering;
    host->worker_unavailable = unavailable;
}

static void observe_status(Host *host)
{
    space_channel_click_status(&host->click, host->status.data);
    const bool heartbeat_lost = field_is(host, "clickHeartbeatLost", "True");
    if (heartbeat_lost && !host->click_heartbeat_lost)
        space_log_write(&host->log, "click stopped: host heartbeat expired");
    host->click_heartbeat_lost = heartbeat_lost;
    const bool point_paused = point_is_current(host) && field_is(host, "pointPaused", "True");
    if (point_paused && !host->click_point_paused)
        space_log_write(&host->log, "click point retained: waiting for the original game window and size");
    else if (!point_paused && host->click_point_paused && point_is_current(host))
        space_log_write(&host->log, "click point restored: original game window and size available");
    host->click_point_paused = point_paused;
    const SpacePointLoss point_loss = space_channel_point_loss(host->status.data, host->point);
    if (point_loss != SPACE_POINT_KEPT) {
        space_log_write(&host->log, point_loss == SPACE_POINT_PLACE_CHANGED ?
            "click point cleared: game location changed" : "click point cleared: Roblox client changed");
        host->point[0] = '\0';
        host->point_loss = point_loss;
    }
    const SpaceField status = space_field(host->status.data, "monitorStatus");
    DWORD attempts = 0;
    const bool counts = space_field_dword(space_field(host->status.data, "reconnectAttempts"), &attempts);
    if (status.length && status.length < sizeof(host->monitor_status) &&
        (!space_field_equal(status, host->monitor_status) ||
            (counts && attempts != host->monitor_attempts))) {
        bool safe = true;
        for (size_t i = 0; i < status.length; ++i) {
            const char ch = status.data[i];
            if ((ch < 'a' || ch > 'z') && ch != '-') { safe = false; break; }
        }
        if (safe) {
            memcpy(host->monitor_status, status.data, status.length);
            host->monitor_status[status.length] = '\0';
            char entry[96];
            if (counts) {
                host->monitor_attempts = attempts;
                snprintf(entry, sizeof(entry), "monitor=%s attempt=%lu", host->monitor_status, attempts);
            } else {
                snprintf(entry, sizeof(entry), "monitor=%s", host->monitor_status);
            }
            space_log_write(&host->log, entry);
        }
    }
    const SpaceField id = space_field(host->status.data, "disconnectId");
    SpaceTime when;
    const SpaceField stamp = space_field(host->status.data, "disconnectAt");
    if (host->relay && id.length == SPACE_ID_CAPACITY - 1 && !space_field_equal(id, host->last_disconnect) &&
        space_parse_utc(stamp.data, stamp.length, &when) && when >= host->started) {
        char identifier[SPACE_ID_CAPACITY];
        memcpy(identifier, id.data, id.length);
        identifier[id.length] = '\0';
        const SpaceTime now = space_utc_now();
        if (space_valid_id(identifier) && when <= now + 2 * SPACE_SECOND && now <= when + 120 * SPACE_SECOND) {
            memcpy(host->last_disconnect, identifier, sizeof(identifier));
            DWORD code = 0;
            const bool have_code = space_field_dword(space_field(host->status.data, "disconnectCode"), &code) && code;
            char message[150];
            if (have_code)
                snprintf(message, sizeof(message), host->english ? "Roblox disconnected. Error %lu." : "Roblox 掉线。错误码 %lu。", code);
            else
                strcpy_s(message, sizeof(message), host->english ? "Roblox disconnected." : "Roblox 掉线。");
            space_log_write(&host->log, message);
            space_relay_queue(host->relay, message, now);
        }
    }
}

static bool begin(Host *host, const char *action)
{
    SpaceMessage message = {0};
    strcpy_s(message.action, sizeof(message.action), action);
    return space_channel_begin(&host->channel, &message, space_utc_now() + 10 * SPACE_SECOND);
}

static void read_reply(Host* host, const SpaceMessage* message)
{
    if (!message->ok) {
        if (!strcmp(message->action, "restore-point"))
            return;
        wchar_t error[384];
        if (!host->english && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, message->error, -1,
            error, sizeof(error) / sizeof(error[0])) > 1)
            detail(host, error);
        else
            detail(host, tr(host, L"工作区操作失败。", L"The workspace operation did not complete."));
        host->selecting = false;
        return;
    }
    if (!strcmp(message->action, "capture")) {
        SpacePath image;
        POINT selected = {0};
        const SIZE size = { message->width, message->height };
        bool confirmed = false;
        if (space_frame_path(host->shared.text, message->id, &image)) {
            confirmed = space_pick_snapshot(host->window, image.text, size, host->english, &selected);
            DeleteFileW(image.text);
        }
        if (confirmed && !host->closing && IsWindow(host->window)) {
            SpaceMessage point = { .action = "point", .x = selected.x, .y = selected.y,
                .width = size.cx, .height = size.cy };
            if (space_channel_begin(&host->channel, &point, space_utc_now() + 10 * SPACE_SECOND))
                return;
        }
        host->selecting = false;
    }
    else if (!strcmp(message->action, "point") || !strcmp(message->action, "restore-point")) {
        memcpy(host->point, message->id, sizeof(host->point));
        host->point_loss = SPACE_POINT_KEPT;
        host->selecting = false;
        if (!strcmp(message->action, "point"))
            save_point(host, (POINT) { message->x, message->y }, (SIZE) { message->width, message->height });
    }
}

static void close_host(Host *host, SpaceExit mode)
{
    if (host->closing) return;
    if (host->preview) { DestroyWindow(host->window); return; }
    if (host->cleanup_retry) {
        mode = SPACE_EXIT_ALL;
        if (!space_lifecycle_running(&host->life) && !space_lifecycle_start(&host->life, host->root.text, true)) {
            detail(host, tr(host, L"无法启动退出重试。", L"Could not retry shutdown."));
            return;
        }
    }
    space_channel_cancel(&host->channel);
    space_channel_click(&host->channel, &host->click, false);
    if (!space_lifecycle_stop(&host->life, mode)) {
        detail(host, tr(host, L"无法发送退出指令，请重试。", L"Could not send the shutdown request. Try again."));
        return;
    }
    host->exit_mode = mode;
    host->closing = true;
    host->close_deadline = GetTickCount64() + 65000;
    host->alerts_deadline = GetTickCount64() + 16000;
    if (host->relay)
        space_relay_stop(host->relay, on_battery() ?
            (host->english ? "Roblox Space is closing because this computer switched to battery power." :
                "电脑已切换为电池供电，Roblox 和空间正在完全退出。") : "");
    host->waiting_off = host->selecting = false;
    space_log_write(&host->log, mode == SPACE_EXIT_ALL ? "full exit requested" : "exit requested with Duo retained");
    ShowWindow(host->window, SW_HIDE);
    space_viewer_terminate(&host->viewer);
    space_shield_lock(&host->shield, false);
    remove_tray(host);
    if (host->hotkey) UnregisterHotKey(host->window, 1);
    host->hotkey = false;
}

static void poll_close(Host *host, uint64_t now)
{
    if (!space_lifecycle_running(&host->life) && !space_viewer_alive(&host->viewer)) {
        SpaceMessage reply;
        if (!host->life.owner || (space_lifecycle_message(&host->life, L"space-components-result-", &reply) &&
            space_exit_confirmed(host->exit_mode, &reply))) {
            if (host->relay && !space_relay_stopped(host->relay) && now < host->alerts_deadline)
                return;
            if (host->relay && !space_relay_stopped(host->relay))
                space_log_write(&host->log, "notification shutdown exceeded the wait limit");
            if (host->relay && space_relay_pause_error(host->relay)) {
                char error[64];
                snprintf(error, sizeof(error), "cloud pause failed error=%d", (int)space_relay_pause_error(host->relay));
                space_log_write(&host->log, error);
            }
            char entry[96];
            snprintf(entry, sizeof(entry), "exit confirmed: %s", host->life.owner ? reply.action : "application closed");
            space_log_write(&host->log, entry);
            space_lifecycle_forget(&host->life);
            DestroyWindow(host->window);
            return;
        }
    } else if (now < host->close_deadline) {
        return;
    }
    host->closing = host->ready = host->opening = false;
    host->cleanup_retry = true;
    space_relay_free(host->relay);
    host->relay = space_relay_create(host->settings_path.text);
    detail(host, tr(host, L"未能确认全部退出。再按 X 重试。", L"Shutdown could not be confirmed. Press X to retry."));
    space_log_write(&host->log, "workspace exit could not be confirmed");
    add_tray(host);
    if (!host->hotkey) host->hotkey = RegisterHotKey(host->window, 1, MOD_NOREPEAT, VK_F6);
    ShowWindow(host->window, SW_RESTORE);
    update_labels(host);
}

static void tick(Host *host)
{
    if (host->preview) return;
    const uint64_t tick_now = GetTickCount64();
    const SpaceTime utc = space_utc_now();
    if (!host->closing && !host->cleanup_retry && on_battery()) close_host(host, SPACE_EXIT_ALL);
    if (host->relay) {
        space_relay_tick(host->relay, utc, tick_now);
        wchar_t notice[512];
        if (!host->closing && space_relay_desktop(host->relay, utc, notice, sizeof(notice) / sizeof(notice[0])))
            desktop_notice(host, notice);
    }
    if (host->closing) { poll_close(host, tick_now); return; }
    if (host->cleanup_retry || !host->life.owner) { update_labels(host); return; }
    if (!space_lifecycle_running(&host->life)) {
        SpaceMessage result;
        host->cleanup_retry = !space_lifecycle_message(&host->life, L"space-components-result-", &result) ||
            !result.ok;
        host->opening = host->ready = false;
        host->session = host->worker_pid = 0;
        space_bytes_free(&host->status);
        space_viewer_terminate(&host->viewer);
        space_shield_lock(&host->shield, false);
        detail(host, host->cleanup_retry ? tr(host, L"空间未完全关闭。按 X 清理后重试。", L"Workspace shutdown is unconfirmed. Press X to retry.") :
            tr(host, L"空间启动失败，请检查 Duo 配置。", L"Workspace failed to start. Check Duo setup."));
        if (!host->cleanup_retry) space_lifecycle_forget(&host->life);
        space_log_write(&host->log, "workspace manager stopped");
        update_labels(host);
        return;
    }
    if (!host->session) {
        SpaceWorkspaceReady ready;
        if (space_lifecycle_ready(&host->life, utc, &ready)) host->session = ready.session;
        else if (tick_now >= host->startup_deadline)
            detail(host, tr(host, L"空间启动超时，可以关闭后重试。", L"Workspace startup timed out. Close and retry."));
    }
    if (tick_now >= host->next_heartbeat) {
        const bool published = space_channel_heartbeat(&host->channel, utc);
        if (!published && !host->heartbeat_write_failed)
            space_log_write(&host->log, "click heartbeat publication failed");
        host->heartbeat_write_failed = !published;
        host->next_heartbeat = tick_now + (published ? 1000 : 250);
    }
    if (host->session && tick_now >= host->next_status) {
        if (!host->worker_pid || tick_now >= host->next_worker_state) {
            worker_state(host);
            host->next_worker_state = tick_now + 1000;
        }
        SpaceBytes fresh = { 0 };
        if (space_channel_status(&host->channel, host->session, host->worker_pid, utc, &fresh)) {
            space_bytes_free(&host->status);
            host->status = fresh;
            if (host->opening) {
                host->opening = false;
                host->ready = true;
                detail(host, L"");
                space_log_write(&host->log, "workspace components ready");
            }
            observe_status(host);
        }
        else if (host->status.data && !space_status_matches(host->status.data, host->session, host->worker_pid, utc)) {
            space_bytes_free(&host->status);
        }
        host->next_status = tick_now + 160;
    }
    restore_viewer(host, tick_now);
    const bool shield_was_visible = IsWindowVisible(host->shield.window);
    space_shield_lock(&host->shield, host->click.locked);
    if (shield_was_visible && !host->click.locked) space_viewer_focus(&host->viewer, false);
    if (host->waiting_off) {
        if (!host->click.pending && !host->click.locked && !host->click.desired) {
            host->waiting_off = false;
            if (!begin(host, "capture")) host->selecting = false;
        } else if (utc >= host->point_deadline) {
            host->waiting_off = host->selecting = false;
            detail(host, tr(host, L"未能确认点击已停止。", L"Click stop could not be confirmed."));
        }
    }
    if (host->ready && host->streaming && host->status.data && !host->point[0] &&
        host->point_loss == SPACE_POINT_KEPT && host->has_saved_point &&
        !host->channel.id[0] && !host->selecting && !host->waiting_off && tick_now >= host->next_restore) {
        SpaceMessage restore = { .action = "restore-point",
            .x = host->saved_point.x, .y = host->saved_point.y,
            .width = host->saved_size.cx, .height = host->saved_size.cy };
        space_channel_begin(&host->channel, &restore, utc + 5 * SPACE_SECOND);
        host->next_restore = tick_now + 1500;
    }
    SpaceMessage reply;
    if (space_channel_reply(&host->channel, utc, &reply)) read_reply(host, &reply);
    if (IsWindow(host->window)) update_labels(host);
}

static void click_toggle(Host *host)
{
    if (host->closing || host->preview)
        return;
    const bool stop = host->click.desired || host->click.locked || field_is(host, "clicking", "True");
    if (stop || (!host->selecting && !host->channel.id[0] &&
        host->streaming && host->status.data && point_is_current(host))) {
        if (space_channel_click(&host->channel, &host->click, !stop))
            space_shield_lock(&host->shield, host->click.locked);
    }
}

static void show_host(Host *host)
{
    if (host->closing) return;
    ShowWindow(host->window, SW_RESTORE);
    SetForegroundWindow(host->window);
    space_viewer_focus(&host->viewer, host->click.locked);
}

static void command(Host *host, int id)
{
    if (host->closing) return;
    switch (id) {
    case ID_START: start(host); break;
    case ID_MONITOR:
        if (host->status.data && !host->channel.id[0]) {
            const bool on = field_is(host, "monitoring", "True");
            if (on) space_channel_click(&host->channel, &host->click, false);
            begin(host, on ? "monitor-off" : "monitor-on");
        }
        break;
    case ID_PICK:
        if (host->status.data && host->streaming && !host->channel.id[0] && !host->selecting &&
            space_channel_click(&host->channel, &host->click, false)) {
            host->point[0] = '\0';
            host->selecting = host->waiting_off = true;
            host->point_deadline = space_utc_now() + 10 * SPACE_SECOND;
        }
        break;
    case ID_CLICK: click_toggle(host); break;
    case ID_KEYBOARD: space_viewer_focus(&host->viewer, host->click.locked); break;
    case ID_LANGUAGE:
        host->english = !host->english;
        host->detail[0] = L'\0';
        layout(host);
        if (!host->preview) {
            SpacePath language;
            const char *value = host->english ? "en" : "zh-Hans";
            if (space_path_join(&language, host->local.text, L"ui-language.txt"))
                space_publish(language.text, value, strlen(value));
        }
        break;
    case ID_SETUP:
        if (!host->preview && !space_lifecycle_running(&host->life)) {
            SpacePath setup;
            if (!space_path_join(&setup, host->root.text, L"FirstSetup.exe") ||
                (INT_PTR)ShellExecuteW(host->window, L"open", setup.text, NULL, host->root.text, SW_SHOWNORMAL) <= 32)
                detail(host, tr(host, L"首次配置程序不可用。", L"First Setup is unavailable."));
        }
        break;
    case ID_PHONE:
        if (!host->preview && host->relay && space_mobile_dialog(host->window, host->settings_path.text, host->english))
            space_relay_reload(host->relay);
        break;
    case ID_TEST_ALERT:
        if (host->relay) space_relay_queue(host->relay,
            host->english ? "Roblox Space phone alert test." : "Roblox 空间手机通知测试。", space_utc_now());
        break;
    case ID_ABOUT: {
        wchar_t about[256];
        swprintf(about, sizeof(about) / sizeof(about[0]), L"%ls\n\n%ls %ls (%hs)\n%ls %hs\n%hs",
            tr(host, L"由 ChatGPT 完全制作", L"Made entirely by ChatGPT"),
            tr(host, L"版本", L"Version"), SPACE_PRODUCT_VERSION_W, SPACE_ARCHITECTURE,
            tr(host, L"构建", L"Build"), SPACE_BUILD_ID, SPACE_BUILT_UTC);
        MessageBoxW(host->window, about, L"Roblox Space", MB_OK | MB_ICONINFORMATION);
        break;
    }
    case ID_SHOW: show_host(host); break;
    case ID_KEEP_DUO: close_host(host, SPACE_EXIT_KEEP_DUO); break;
    case ID_EXIT: close_host(host, SPACE_EXIT_ALL); break;
    }
    update_labels(host);
}

static void tray_menu(Host *host)
{
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, ID_SHOW, tr(host, L"显示空间", L"Show workspace"));
    AppendMenuW(menu, MF_STRING, ID_PHONE, tr(host, L"手机通知设置", L"Phone alert settings"));
    AppendMenuW(menu, MF_STRING, ID_TEST_ALERT, tr(host, L"测试通知", L"Test alerts"));
    AppendMenuW(menu, MF_STRING, ID_ABOUT, tr(host, L"关于", L"About"));
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, ID_EXIT, tr(host, L"全部退出（含 Duo 和 Moonlight）", L"Exit all (Duo and Moonlight)"));
    if (space_lifecycle_running(&host->life) && !host->cleanup_retry)
        AppendMenuW(menu, MF_STRING, ID_KEEP_DUO, tr(host, L"退出并保留 Duo", L"Exit and keep Duo running"));
    POINT cursor;
    GetCursorPos(&cursor);
    SetForegroundWindow(host->window);
    const UINT action = TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD, cursor.x, cursor.y, host->window, NULL);
    DestroyMenu(menu);
    if (action) PostMessageW(host->window, WM_COMMAND, action, 0);
}

static void draw_box(HDC dc, RECT area, int radius, COLORREF fill, COLORREF stroke)
{
    const HGDIOBJ brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    const HGDIOBJ pen = SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, fill);
    SetDCPenColor(dc, stroke);
    RoundRect(dc, area.left, area.top, area.right, area.bottom, radius, radius);
    SelectObject(dc, pen);
    SelectObject(dc, brush);
}

static void draw_line(HDC dc, RECT line, COLORREF color)
{
    const HGDIOBJ pen = SelectObject(dc, GetStockObject(DC_PEN));
    SetDCPenColor(dc, color);
    MoveToEx(dc, line.left, line.top, NULL);
    LineTo(dc, line.right, line.bottom);
    SelectObject(dc, pen);
}

static void draw_centered(HDC dc, RECT area, HFONT font, COLORREF color, const wchar_t *text)
{
    const HGDIOBJ old_font = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &area, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, old_font);
}

static void draw_view(Host *host, HDC dc, RECT bounds, const wchar_t *text)
{
    FillRect(dc, &bounds, host->panel_brush);
    if (host->streaming) return;
    const int x = (bounds.left + bounds.right) / 2;
    const int y = view_center_y(host, bounds.bottom - bounds.top);
    const RECT tile = {x - px(host, 26), y - px(host, 66), x + px(host, 26), y - px(host, 14)};
    const RECT screen = {x - px(host, 13), y - px(host, 52), x + px(host, 13), y - px(host, 35)};
    draw_box(dc, tile, px(host, 15), surface, border);
    draw_box(dc, screen, px(host, 4), surface, muted);
    draw_line(dc, (RECT){x, y - px(host, 35), x, y - px(host, 29)}, muted);
    draw_line(dc, (RECT){x - px(host, 6), y - px(host, 29), x + px(host, 7), y - px(host, 29)}, muted);
    draw_centered(dc, (RECT){bounds.left, y - px(host, 3), bounds.right, y + px(host, 22)},
        host->view_font, foreground, text);
}

static void draw_item(Host *host, const DRAWITEMSTRUCT *item)
{
    wchar_t text[160];
    GetWindowTextW(item->hwndItem, text, sizeof(text) / sizeof(text[0]));
    HDC dc = item->hDC;
    RECT bounds = item->rcItem;
    if (item->hwndItem == host->viewport) {
        draw_view(host, dc, bounds, text);
        return;
    }
    if (item->hwndItem == host->version) {
        FillRect(dc, &bounds, host->brush);
        draw_box(dc, bounds, px(host, 10), dock_surface, border);
        draw_centered(dc, bounds, host->small_font, muted, text);
        return;
    }
    const bool enabled = !(item->itemState & ODS_DISABLED);
    const bool in_view = item->CtlID == ID_START && !host->streaming;
    const bool primary = in_view && enabled;
    const bool header = item->CtlID == ID_SETUP || item->CtlID == ID_PHONE || item->CtlID == ID_LANGUAGE;
    const bool active = item->CtlID == ID_CLICK && (host->click.desired || field_is(host, "clicking", "True"));
    const bool pressed = (item->itemState & ODS_SELECTED) != 0;
    const bool focused = enabled && (item->itemState & ODS_FOCUS) && !(item->itemState & ODS_NOFOCUSRECT);
    const COLORREF base = in_view ? panel : header ? background : dock_surface;
    const COLORREF fill = primary ? (pressed ? RGB(193,199,210) : accent) :
        enabled ? (pressed ? border : header ? dock_surface : surface) : base;
    FillRect(dc, &bounds, in_view ? host->panel_brush : header ? host->brush : host->dock_brush);
    draw_box(dc, bounds, px(host, 9), fill, focused ? foreground : primary ? fill :
        active ? green : enabled ? border : RGB(43,46,51));
    if (primary && focused) {
        RECT inset = bounds;
        InflateRect(&inset, -px(host, 3), -px(host, 3));
        draw_box(dc, inset, px(host, 8), fill, background);
    }
    RECT label_bounds = bounds;
    InflateRect(&label_bounds, -px(host, 8), 0);
    if (item->CtlID == ID_CLICK) {
        wchar_t *shortcut = wcsstr(text, L" · F6");
        if (shortcut) *shortcut = L'\0';
        const int middle = (bounds.top + bounds.bottom) / 2;
        const RECT key = {bounds.right - px(host, 35), middle - px(host, 10),
            bounds.right - px(host, 8), middle + px(host, 10)};
        draw_box(dc, key, px(host, 7), background, border);
        draw_centered(dc, key, host->small_font, enabled ? foreground : disabled, L"F6");
        label_bounds.right = key.left - px(host, 4);
    }
    draw_centered(dc, label_bounds, host->base_font, primary ? background : active ? green :
        enabled ? foreground : disabled, text);
}

static void draw_background(Host *host, HDC dc)
{
    RECT client;
    GetClientRect(host->window, &client);
    FillRect(dc, &client, host->brush);
    if (!IsRectEmpty(&host->frame))
        draw_box(dc, host->frame, 1, panel, border);
    if (!IsRectEmpty(&host->dock)) {
        draw_box(dc, host->dock, px(host, 15), dock_surface, border);
        const int inset = px(host, 12), divider = host->dock.top + px(host, 48);
        draw_line(dc, (RECT){host->dock.left + inset, divider, host->dock.right - inset, divider}, border);
    }
    const int x = px(host, 24);
    const RECT tile = {x, px(host, 20), x + px(host, 40), px(host, 60)};
    const RECT screen = {x + px(host, 10), px(host, 32), x + px(host, 30), px(host, 49)};
    draw_box(dc, tile, px(host, 12), surface, border);
    draw_box(dc, screen, px(host, 4), surface, accent);
    draw_line(dc, (RECT){x + px(host, 10), px(host, 37), x + px(host, 30), px(host, 37)}, accent);
    draw_line(dc, (RECT){x + px(host, 17), px(host, 37), x + px(host, 17), px(host, 48)}, accent);
    const RECT dot = {px(host, 77), px(host, 51), px(host, 83), px(host, 57)};
    draw_box(dc, dot, px(host, 6), host->state_color, host->state_color);
}

static HWND control(Host *host, const wchar_t *type, DWORD style, int id)
{
    return CreateWindowW(type, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | style,
        0, 0, 0, 0, host->window, (HMENU)(INT_PTR)id, NULL, NULL);
}

static bool host_controls(Host *host)
{
    host->dpi = GetDpiForWindow(host->window);
    if (!host->dpi) host->dpi = 96;
    host->brush = CreateSolidBrush(background);
    host->panel_brush = CreateSolidBrush(panel);
    host->dock_brush = CreateSolidBrush(dock_surface);
    host->heading = control(host, L"STATIC", SS_CENTERIMAGE | SS_ENDELLIPSIS, 0);
    host->version = control(host, L"STATIC", SS_OWNERDRAW, 0);
    host->subheading = control(host, L"STATIC", SS_CENTERIMAGE, 0);
    host->viewport = control(host, L"STATIC", SS_OWNERDRAW | WS_CLIPCHILDREN, 0);
    host->footer = control(host, L"STATIC", SS_ENDELLIPSIS, 0);
    host->credit = control(host, L"STATIC", SS_RIGHT | SS_ENDELLIPSIS, 0);
    host->language = control(host, L"BUTTON", BS_OWNERDRAW | WS_TABSTOP, ID_LANGUAGE);
    host->phone = control(host, L"BUTTON", BS_OWNERDRAW | WS_TABSTOP, ID_PHONE);
    host->phone_status = control(host, L"STATIC", SS_ENDELLIPSIS, 0);
    if (!host->brush || !host->panel_brush || !host->dock_brush || !host->heading || !host->version || !host->subheading || !host->viewport ||
        !host->footer || !host->credit || !host->language || !host->phone || !host->phone_status)
        return false;
    const int ids[] = {ID_START, ID_MONITOR, ID_PICK, ID_CLICK, ID_KEYBOARD, ID_SETUP};
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); ++i) {
        host->buttons[i] = control(host, L"BUTTON", BS_OWNERDRAW | WS_TABSTOP, ids[i]);
        if (!host->buttons[i]) return false;
    }
    if (!space_shield_create(&host->shield, host->window, host->viewport))
        return false;
    configure_fonts(host);
    layout(host);
    update_labels(host);
    if (!host->preview) {
        host->hotkey = RegisterHotKey(host->window, 1, MOD_NOREPEAT, VK_F6);
        if (!SetTimer(host->window, 1, 80, NULL)) return false;
        add_tray(host);
        PostMessageW(host->window, START_EVENT, 0, 0);
    }
    return true;
}

static LRESULT CALLBACK host_window(HWND window, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_NCCREATE) {
        Host *host = ((const CREATESTRUCTW *)l)->lpCreateParams;
        host->window = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)host);
    }
    Host *host = (Host *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (!host) return DefWindowProcW(window, msg, w, l);
    switch (msg) {
    case WM_CREATE: return host_controls(host) ? 0 : -1;
    case WM_SIZE:
        if (w == SIZE_MINIMIZED) space_shield_sync(&host->shield);
        else layout(host);
        return 0;
    case WM_MOVE: space_shield_sync(&host->shield); return 0;
    case WM_GETMINMAXINFO: ((MINMAXINFO *)l)->ptMinTrackSize = (POINT){px(host, 700), px(host, 450)}; return 0;
    case WM_DPICHANGED: {
        host->dpi = LOWORD(w);
        configure_fonts(host);
        const RECT *area = (const RECT *)l;
        SetWindowPos(window, NULL, area->left, area->top, area->right - area->left, area->bottom - area->top,
            SWP_NOACTIVATE | SWP_NOZORDER);
        layout(host);
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)w;
        const HWND control = (HWND)l;
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, control == host->heading || control == host->footer ? foreground : muted);
        return (LRESULT)(control == host->footer || control == host->credit || control == host->phone_status ?
            host->dock_brush : host->brush);
    }
    case WM_ERASEBKGND: draw_background(host, (HDC)w); return TRUE;
    case WM_DRAWITEM: draw_item(host, (const DRAWITEMSTRUCT *)l); return TRUE;
    case WM_COMMAND: command(host, LOWORD(w)); return 0;
    case WM_HOTKEY: if (w == 1) click_toggle(host); return 0;
    case WM_TIMER: if (w == 1) tick(host); return 0;
    case WM_POWERBROADCAST:
        if (!host->preview && !host->cleanup_retry && on_battery()) close_host(host, SPACE_EXIT_ALL);
        return TRUE;
    case WM_QUERYENDSESSION:
        if (space_lifecycle_running(&host->life)) space_lifecycle_stop(&host->life, SPACE_EXIT_ALL);
        return TRUE;
    case WM_CLOSE: close_host(host, SPACE_EXIT_ALL); return 0;
    case WM_DESTROY:
        if (host->hotkey) UnregisterHotKey(window, 1);
        remove_tray(host);
        KillTimer(window, 1);
        PostQuitMessage(0);
        return 0;
    case TRAY_EVENT:
        if (l == WM_RBUTTONUP) tray_menu(host);
        else if (l == WM_LBUTTONUP || l == WM_LBUTTONDBLCLK) show_host(host);
        return 0;
    case START_EVENT: start(host); update_labels(host); return 0;
    case SHOW_EVENT: show_host(host); return 0;
    }
    return DefWindowProcW(window, msg, w, l);
}

static bool initialize(Host *host)
{
    if (!space_module_path(&host->root) || !space_path_parent(&host->root) ||
        !space_known_folder(&host->local, &FOLDERID_LocalAppData) || !space_path_join(&host->local, host->local.text, L"RobloxSpace") ||
        !space_known_folder(&host->shared, &FOLDERID_ProgramData) || !space_path_join(&host->shared, host->shared.text, L"RobloxSpace") ||
        !space_path_join(&host->pairing, host->local.text, L"PairedClient") ||
        !space_path_join(&host->viewer_profile, host->local.text, L"ViewerProfile") ||
        !space_path_join(&host->viewer_program, host->root.text, L"runtime\\Moonlight\\Moonlight.exe") ||
        !space_path_join(&host->log_path, host->local.text, L"entry-launch.log") ||
        !space_path_join(&host->settings_path, host->local.text, L"mobile-settings.dat") ||
        !space_path_join(&host->point_path, host->local.text, L"saved-point.txt"))
        return false;
    host->life.folder = host->channel.folder = host->shared.text;
    SpacePath language;
    SpaceBytes stored;
    if (!host->preview && space_path_join(&language, host->local.text, L"ui-language.txt") &&
        space_read_state(language.text, 64, &stored)) {
        host->english = !strcmp(stored.data, "en");
        space_bytes_free(&stored);
    }
    if (!host->preview) {
        if (CreateDirectoryW(host->local.text, NULL) || GetLastError() == ERROR_ALREADY_EXISTS)
            host->log.path = host->log_path.text;
        space_log_write(&host->log, "application opened");
        host->started = space_utc_now();
        host->relay = space_relay_create(host->settings_path.text);
        load_saved_point(host);
    }
    return true;
}

static RECT control_bounds(Host *host, HWND control)
{
    RECT area = {0};
    GetWindowRect(control, &area);
    MapWindowPoints(NULL, host->window, (POINT *)&area, 2);
    return area;
}

static bool verify_layout(Host *host)
{
    host->streaming = false;
    SetWindowPos(host->window, NULL, 0, 0, px(host, 700), px(host, 450),
        SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    layout(host);
    const RECT start = control_bounds(host, host->buttons[0]);
    RECT intersection;
    if (!IntersectRect(&intersection, &start, &host->frame) || !EqualRect(&intersection, &start))
        return false;
    host->streaming = true;
    layout(host);
    const RECT stream = control_bounds(host, host->viewport);
    const RECT restore = control_bounds(host, host->buttons[0]);
    const RECT keyboard = control_bounds(host, host->buttons[4]);
    const RECT title = control_bounds(host, host->heading), version = control_bounds(host, host->version);
    const RECT setup = control_bounds(host, host->buttons[5]);
    const RECT footer = control_bounds(host, host->footer), phone = control_bounds(host, host->phone_status);
    const RECT credit = control_bounds(host, host->credit);
    const LONG aspect_error = (stream.right - stream.left) * 9 - (stream.bottom - stream.top) * 16;
    wchar_t text[64];
    GetWindowTextW(host->version, text, sizeof(text) / sizeof(text[0]));
    if (wcscmp(text, version_label)) return false;
    HDC dc = GetDC(host->window);
    if (!dc) return false;
    const bool text_fits = GetWindowTextW(host->heading, text, sizeof(text) / sizeof(text[0])) &&
        text_width(dc, host->title_font, text) <= title.right - title.left &&
        text_width(dc, host->small_font, version_label) <= version.right - version.left;
    ReleaseDC(host->window, dc);
    return text_fits &&
        restore.top >= host->dock.top && keyboard.right <= host->dock.right && keyboard.bottom <= footer.top &&
        footer.bottom <= phone.top && phone.right <= credit.left && credit.bottom <= host->dock.bottom &&
        title.right <= version.left && version.right <= setup.left && aspect_error > -16 && aspect_error < 16;
}

static int run(HINSTANCE instance, Host *host, bool test)
{
    host->dpi = 96;
    host->icon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    const WNDCLASSW wc = { .hInstance = instance, .lpszClassName = window_class, .lpfnWndProc = host_window,
        .hIcon = host->icon, .hCursor = LoadCursorW(NULL, IDC_ARROW) };
    if (!RegisterClassW(&wc))
        return (int)GetLastError();
    HWND window = CreateWindowExW(0, window_class, L"Roblox Space", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 1020, 720, NULL, NULL, instance, host);
    if (!window)
        return ERROR_GEN_FAILURE;
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    if (test) {
        char sample[] = "monitorStatus=offline";
        host->status = (SpaceBytes){sample, sizeof(sample) - 1};
        command(host, ID_LANGUAGE);
        wchar_t text[64];
        GetWindowTextW(host->buttons[0], text, sizeof(text) / sizeof(text[0]));
        bool valid = !wcscmp(text, L"Start space") && IsWindow(host->viewport) && IsWindow(host->shield.window) &&
            verify_layout(host);
        GetWindowTextW(host->footer, text, sizeof(text) / sizeof(text[0]));
        valid = valid && !wcscmp(text, L"Waiting for Roblox to be reachable…");
        command(host, ID_LANGUAGE);
        GetWindowTextW(host->buttons[0], text, sizeof(text) / sizeof(text[0]));
        valid = valid && !wcscmp(text, L"启动空间");
        GetWindowTextW(host->footer, text, sizeof(text) / sizeof(text[0]));
        valid = valid && !wcscmp(text, L"等待 Roblox 网络恢复…");
        valid = valid && verify_layout(host);
        host->status = (SpaceBytes){0};
        host->dpi = 144;
        configure_fonts(host);
        valid = valid && verify_layout(host);
        command(host, ID_LANGUAGE);
        valid = valid && verify_layout(host);
        wchar_t temp[MAX_PATH], folder[MAX_PATH];
        const DWORD size = GetTempPathW(MAX_PATH, temp);
        if (size && size < MAX_PATH && GetTempFileNameW(temp, L"rbf", 0, folder) &&
            DeleteFileW(folder) && CreateDirectoryW(folder, NULL)) {
            host->preview = false;
            host->streaming = false;
            host->click.desired = host->click.locked = true;
            SpaceChannel original = host->channel;
            host->channel.folder = folder;
            click_toggle(host);
            valid = valid && !host->click.desired && !strncmp(host->click.command, "off|", 4);
            host->preview = true;
            host->channel = original;
            SpacePath output;
            if (space_path_join(&output, folder, L"host-command"))
                DeleteFileW(output.text);
            RemoveDirectoryW(folder);
        } else {
            valid = false;
        }
        DestroyWindow(window);
        return valid ? 0 : 1;
    }
    ShowWindow(window, SW_SHOWNORMAL);
    MSG message;
    BOOL received;
    while ((received = GetMessageW(&message, NULL, 0, 0)) > 0) {
        if (message.message == WM_KEYDOWN && message.wParam == VK_TAB &&
            (message.hwnd == window || (GetParent(message.hwnd) == window && message.hwnd != host->viewport))) {
            HWND next = GetNextDlgTabItem(window, message.hwnd == window ? NULL : message.hwnd,
                (GetKeyState(VK_SHIFT) & 0x8000) != 0);
            if (next) {
                SetFocus(next);
                continue;
            }
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return received < 0 ? ERROR_GEN_FAILURE : (int)message.wParam;
}

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE previous, _In_ PWSTR arguments, _In_ int show)
{
    (void)previous; (void)show;
    const bool test = !wcscmp(arguments, L"--self-test");
    const bool preview = test || !wcscmp(arguments, L"--preview");
    if (*arguments && !preview) return ERROR_INVALID_PARAMETER;
    if (FAILED(RoInitialize(RO_INIT_SINGLETHREADED))) return ERROR_GEN_FAILURE;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HANDLE single = NULL;
    if (!preview) {
        single = CreateMutexW(NULL, FALSE, L"Local\\RobloxSpaceHostF6");
        if (!single || GetLastError() == ERROR_ALREADY_EXISTS) {
            HWND existing = FindWindowW(window_class, NULL);
            if (existing) PostMessageW(existing, SHOW_EVENT, 0, 0);
            if (single) CloseHandle(single);
            RoUninitialize();
            return existing ? 0 : ERROR_BUSY;
        }
    }
    Host *host = calloc(1, sizeof(*host));
    int result = ERROR_OUTOFMEMORY;
    if (host) {
        host->preview = preview;
        result = initialize(host) ? run(instance, host, test) : ERROR_GEN_FAILURE;
        space_bytes_free(&host->status);
        space_relay_free(host->relay);
        space_viewer_free(&host->viewer);
        space_shield_free(&host->shield);
        if (host->life.owner) CloseHandle(host->life.owner);
        if (host->brush) DeleteObject(host->brush);
        if (host->panel_brush) DeleteObject(host->panel_brush);
        if (host->dock_brush) DeleteObject(host->dock_brush);
        if (host->base_font) DeleteObject(host->base_font);
        if (host->title_font) DeleteObject(host->title_font);
        if (host->small_font) DeleteObject(host->small_font);
        if (host->view_font) DeleteObject(host->view_font);
        free(host);
    }
    if (single) CloseHandle(single);
    RoUninitialize();
    return result;
}
