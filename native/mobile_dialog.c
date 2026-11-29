#include "mobile_alerts.h"

#include <shellapi.h>
#include <string.h>
#include <wchar.h>

enum { TOKEN = 101, CONNECT, BIND, TEST, PING, KEY, CLOUD_TEST, BOT_FATHER, CLOUD_HELP, COPY_KEY };

typedef struct {
    const wchar_t *path;
    HWND window, token, ping, key, status;
    HWND actions[8];
    UINT dpi;
    bool english, committed, loading;
    char bound_token[184], chat[20], nonce[37];
    SpaceMobileJob *job;
    SpaceMobileJobType work;
} Dialog;

static const wchar_t *translate(const Dialog *dialog, const wchar_t *zh, const wchar_t *en)
{
    return dialog->english ? en : zh;
}

static int scale(const Dialog *dialog, int value) { return MulDiv(value, (int)dialog->dpi, 96); }
static void report(Dialog *dialog, const wchar_t *message) { SetWindowTextW(dialog->status, message); }

static HWND make_control(Dialog *dialog, const wchar_t *kind, const wchar_t *caption,
    DWORD style, int id, int x, int y, int width, int height)
{
    HWND control = CreateWindowExW(!wcscmp(kind, L"EDIT") ? WS_EX_CLIENTEDGE : 0, kind, caption,
        style | WS_CHILD | WS_VISIBLE, scale(dialog, x), scale(dialog, y), scale(dialog, width),
        scale(dialog, height), dialog->window, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    if (control) SendMessageW(control, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
    return control;
}

static HWND text_label(Dialog *dialog, const wchar_t *text, int x, int y, int w, int h)
{
    return make_control(dialog, L"STATIC", text, SS_NOPREFIX, 0, x, y, w, h);
}

static HWND button(Dialog *dialog, const wchar_t *text, int id, int x, int y, int w)
{
    return make_control(dialog, L"BUTTON", text, WS_TABSTOP, id, x, y, w, 32);
}

static HWND edit(Dialog *dialog, int id, int y)
{
    HWND field = make_control(dialog, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD, id, 161, y, 450, 26);
    SendMessageW(field, EM_SETLIMITTEXT, 256, 0);
    return field;
}

static bool edit_text(HWND field, char *out, size_t capacity)
{
    wchar_t text[257];
    const int length = GetWindowTextW(field, text, 257);
    if (length < 0) return false;
    wchar_t *start = text;
    while (*start && wcschr(L" \t\r\n", *start)) ++start;
    wchar_t *end = text + length;
    while (end > start && wcschr(L" \t\r\n", end[-1])) *--end = L'\0';
    const bool ok = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, start, -1, out, (int)capacity, NULL, NULL) > 0;
    SecureZeroMemory(text, sizeof(text));
    return ok;
}

static void set_edit(HWND field, const char *text)
{
    wchar_t wide[257];
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, wide, 257))
        SetWindowTextW(field, wide);
    SecureZeroMemory(wide, sizeof(wide));
}

static bool build(Dialog *dialog)
{
    dialog->loading = true;
    text_label(dialog, translate(dialog, L"Telegram 手机通知", L"Telegram phone alerts"), 20, 18, 370, 25);
    dialog->actions[0] = button(dialog, translate(dialog,L"打开 BotFather",L"Open BotFather"), BOT_FATHER, 451, 15, 160);
    text_label(dialog, translate(dialog,L"机器人 Token",L"Bot token"), 20, 59, 138, 25);
    dialog->token = edit(dialog, TOKEN, 56);
    dialog->actions[1] = button(dialog, translate(dialog,L"连接机器人",L"Connect bot"), CONNECT, 20, 95, 160);
    dialog->actions[2] = button(dialog, translate(dialog,L"完成绑定",L"Finish binding"), BIND, 190, 95, 160);
    dialog->actions[3] = button(dialog, translate(dialog,L"发测试到手机",L"Send test"), TEST, 360, 95, 160);
    text_label(dialog, translate(dialog, L"连接后在 Telegram 点 Start，再回来完成绑定。",
        L"After connecting, press Start in Telegram and finish binding here."), 20, 137, 590, 26);
    text_label(dialog, translate(dialog,L"Healthchecks 断网提醒",L"Healthchecks outage alerts"), 20, 184, 370, 23);
    dialog->actions[4] = button(dialog, translate(dialog,L"打开 Healthchecks",L"Open Healthchecks"), CLOUD_HELP, 451, 177, 160);
    text_label(dialog, translate(dialog,L"心跳网址",L"Ping URL"), 20, 221, 138, 23);
    dialog->ping = edit(dialog, PING, 217);
    text_label(dialog, translate(dialog,L"项目 API Key",L"Project API key"), 20, 258, 138, 23);
    dialog->key = edit(dialog, KEY, 254);
    text_label(dialog, translate(dialog,L"请用专用项目，周期和宽限期都设为 1 分钟并启用 Telegram。",
        L"Use a dedicated project with Telegram, a 1-minute period and a 1-minute grace time."), 20, 294, 590, 34);
    dialog->status = text_label(dialog, L"", 20, 337, 590, 48);
    dialog->actions[5] = button(dialog, translate(dialog,L"验证云端",L"Verify cloud"), CLOUD_TEST, 20, 393, 150);
    dialog->actions[6] = button(dialog, translate(dialog,L"保存并启用",L"Save"), IDOK, 351, 393, 130);
    dialog->actions[7] = button(dialog, translate(dialog,L"复制 API Key",L"Copy API key"), COPY_KEY, 180, 393, 160);
    if (!button(dialog, translate(dialog,L"取消",L"Cancel"), IDCANCEL, 491, 393, 120)) return false;
    if (!dialog->token || !dialog->ping || !dialog->key || !dialog->status) return false;
    for (size_t i = 0; i < 8; ++i) if (!dialog->actions[i]) return false;
    SpaceMobileSettings saved = {0};
    if (space_mobile_load(dialog->path, &saved)) {
        set_edit(dialog->token, saved.token);
        set_edit(dialog->ping, saved.ping_url);
        set_edit(dialog->key, saved.cloud_key);
        strcpy_s(dialog->bound_token, sizeof(dialog->bound_token), saved.token);
        strcpy_s(dialog->chat, sizeof(dialog->chat), saved.chat);
        report(dialog, space_chat_id(saved.chat) ? translate(dialog,L"已绑定 Telegram 私聊。",L"A private Telegram chat is bound.") :
            translate(dialog,L"粘贴 Token 后连接机器人。",L"Paste a bot token to start."));
    } else {
        report(dialog, translate(dialog,L"无法读取旧的通知设置，请检查账户权限。",
            L"Saved alerts could not be read. Check your Windows account."));
    }
    SecureZeroMemory(&saved, sizeof(saved));
    dialog->loading = false;
    return SetTimer(dialog->window, 1, 75, NULL) != 0;
}

static bool clipboard_value(UINT format, const void *data, size_t bytes)
{
    HGLOBAL resource = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!resource) return false;
    void *target = GlobalLock(resource);
    if (target) {
        memcpy(target, data, bytes);
        GlobalUnlock(resource);
        if (SetClipboardData(format, resource)) return true;
    }
    GlobalFree(resource);
    return false;
}

static void copy_key(Dialog *dialog)
{
    SpaceMobileSettings saved = {0};
    bool copied = false;
    if (space_mobile_load(dialog->path, &saved) && saved.cloud_key[0]) {
        wchar_t text[201];
        const int units = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, saved.cloud_key, -1, text, 201);
        const UINT excluded = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
        if (units && excluded && OpenClipboard(dialog->window)) {
            const DWORD flag = 0;
            copied = EmptyClipboard() && clipboard_value(excluded, &flag, sizeof(flag)) &&
                clipboard_value(CF_UNICODETEXT, text, (size_t)units * sizeof(wchar_t));
            CloseClipboard();
        }
        SecureZeroMemory(text, sizeof(text));
    }
    SecureZeroMemory(&saved, sizeof(saved));
    report(dialog, copied ? translate(dialog,L"已复制保存的 API Key。",L"Copied the saved API key.") :
        translate(dialog,L"无法复制保存的 API Key。",L"Could not copy the saved API key."));
}

static bool capture(Dialog *dialog, SpaceMobileSettings *settings, bool cloud_required)
{
    *settings = (SpaceMobileSettings){0};
    if (!edit_text(dialog->token, settings->token, sizeof(settings->token)) ||
        !edit_text(dialog->ping, settings->ping_url, sizeof(settings->ping_url)) ||
        !edit_text(dialog->key, settings->cloud_key, sizeof(settings->cloud_key)))
        return false;
    if (!strcmp(settings->token, dialog->bound_token)) strcpy_s(settings->chat, sizeof(settings->chat), dialog->chat);
    settings->phone = settings->token[0] != '\0';
    settings->cloud = cloud_required || settings->ping_url[0] || settings->cloud_key[0];
    return true;
}

static void input_enabled(Dialog *dialog, bool enabled)
{
    for (size_t i = 0; i < 8; ++i) EnableWindow(dialog->actions[i], enabled);
    SendMessageW(dialog->token, EM_SETREADONLY, !enabled, 0);
    SendMessageW(dialog->ping, EM_SETREADONLY, !enabled, 0);
    SendMessageW(dialog->key, EM_SETREADONLY, !enabled, 0);
}

static void finish(Dialog *dialog)
{
    SpaceMobileResult result;
    if (!space_mobile_collect(&dialog->job, &result)) return;
    input_enabled(dialog, true);
    if (result.error) { report(dialog, space_mobile_error(result.error, dialog->english)); return; }
    if (dialog->work == SPACE_JOB_PHONE) {
        char id[SPACE_ID_CAPACITY];
        if (!space_new_id(id) || !edit_text(dialog->token, dialog->bound_token, sizeof(dialog->bound_token))) return;
        dialog->chat[0] = '\0';
        memcpy(dialog->nonce, "rbx_", 4);
        size_t index = 4;
        for (const char *p = id; *p; ++p) if (*p != '-') dialog->nonce[index++] = *p;
        dialog->nonce[index] = '\0';
        wchar_t url[144], help[200];
        swprintf(url, 144, L"https://t.me/%hs?start=%hs", result.text, dialog->nonce);
        ShellExecuteW(dialog->window, L"open", url, NULL, NULL, SW_SHOWNORMAL);
        swprintf(help, 200, translate(dialog,L"在 Telegram 点 Start，或发送 /start %hs",
            L"In Telegram, press Start or send /start %hs"), dialog->nonce);
        report(dialog, help);
    } else if (dialog->work == SPACE_JOB_BIND) {
        strcpy_s(dialog->chat, sizeof(dialog->chat), result.text);
        report(dialog, translate(dialog,L"绑定完成，可以发测试消息并保存。",L"Binding complete. You can send a test and save."));
    } else if (dialog->work == SPACE_JOB_VERIFY) {
        report(dialog, translate(dialog,L"云端规则和 Telegram 渠道已验证。保存后才会发送心跳。",
            L"Cloud rules and Telegram integration verified. Heartbeats start after saving."));
    } else {
        report(dialog, translate(dialog,L"Telegram 已接收测试消息，请查看手机。",L"Telegram accepted the test. Check your phone."));
    }
}

static void run_command(Dialog *dialog, int id, WORD code)
{
    if (id == IDCANCEL) { DestroyWindow(dialog->window); return; }
    if (id == TOKEN && code == EN_CHANGE && !dialog->loading) {
        char token[184];
        if (!edit_text(dialog->token, token, sizeof(token)) || strcmp(token, dialog->bound_token)) {
            dialog->chat[0] = dialog->nonce[0] = '\0';
            report(dialog, translate(dialog,L"Token 已更改，请重新绑定。",L"The token changed. Bind the bot again."));
        }
        SecureZeroMemory(token, sizeof(token));
        return;
    }
    if (dialog->job) return;
    if (id == BOT_FATHER || id == CLOUD_HELP) {
        ShellExecuteW(dialog->window, L"open", id == BOT_FATHER ? L"https://t.me/BotFather" : L"https://healthchecks.io/",
            NULL, NULL, SW_SHOWNORMAL);
        return;
    }
    if (id == COPY_KEY) { copy_key(dialog); return; }
    if (id != CONNECT && id != BIND && id != TEST && id != CLOUD_TEST && id != IDOK) return;
    SpaceMobileSettings settings;
    const bool valid = capture(dialog, &settings, id == CLOUD_TEST);
    if (!valid || ((id == IDOK || id == CLOUD_TEST || id == TEST) && !space_mobile_valid(&settings))) {
        report(dialog, space_mobile_error(SPACE_MOBILE_SETTINGS, dialog->english));
    } else if (id == IDOK) {
        if (space_mobile_save(dialog->path, &settings)) {
            dialog->committed = true;
            DestroyWindow(dialog->window);
        } else {
            report(dialog, translate(dialog,L"无法保存通知设置。",L"Alert settings could not be saved."));
        }
    } else {
        dialog->work = id == CONNECT ? SPACE_JOB_PHONE : id == BIND ? SPACE_JOB_BIND :
            id == CLOUD_TEST ? SPACE_JOB_VERIFY : SPACE_JOB_SEND;
        const char *text = id == BIND ? dialog->nonce : id == TEST ?
            (dialog->english ? "Roblox Space phone alert test." : "Roblox 空间手机通知测试。") : NULL;
        dialog->job = space_mobile_job(dialog->work, &settings, text);
        if (dialog->job) {
            input_enabled(dialog, false);
            report(dialog, translate(dialog,L"正在连接…",L"Connecting…"));
        } else {
            report(dialog, space_mobile_error(SPACE_MOBILE_CONNECTION, dialog->english));
        }
    }
    SecureZeroMemory(&settings, sizeof(settings));
}

static LRESULT CALLBACK mobile_window(HWND window, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_NCCREATE) {
        Dialog *dialog = ((const CREATESTRUCTW *)l)->lpCreateParams;
        dialog->window = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)dialog);
    }
    Dialog *dialog = (Dialog *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (dialog) {
        switch (message) {
        case WM_CREATE: return build(dialog) ? 0 : -1;
        case WM_COMMAND: run_command(dialog, LOWORD(w), HIWORD(w)); return 0;
        case WM_TIMER: finish(dialog); return 0;
        case WM_CLOSE: DestroyWindow(window); return 0;
        case WM_DESTROY: KillTimer(window, 1); return 0;
        }
    }
    return DefWindowProcW(window, message, w, l);
}

bool space_mobile_dialog(HWND owner, const wchar_t *path, bool english)
{
    Dialog dialog = { .path = path, .english = english, .dpi = GetDpiForWindow(owner) };
    if (!dialog.dpi) dialog.dpi = 96;
    const HINSTANCE instance = GetModuleHandleW(NULL);
    const wchar_t name[] = L"RobloxSpacePhoneAlerts";
    const WNDCLASSW type = { .hInstance = instance, .lpszClassName = name, .lpfnWndProc = mobile_window,
        .hCursor = LoadCursorW(NULL, IDC_ARROW), .hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1) };
    if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    RECT size = {0, 0, scale(&dialog, 632), scale(&dialog, 445)}, parent;
    AdjustWindowRectExForDpi(&size, style, FALSE, WS_EX_DLGMODALFRAME, dialog.dpi);
    if (!GetWindowRect(owner, &parent)) return false;
    const int width = size.right - size.left, height = size.bottom - size.top;
    HWND window = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, name,
        translate(&dialog,L"手机通知",L"Phone alerts"), style,
        (parent.left + parent.right - width) / 2, (parent.top + parent.bottom - height) / 2,
        width, height, owner, NULL, instance, &dialog);
    if (window) {
        EnableWindow(owner, FALSE);
        ShowWindow(window, SW_SHOW);
        MSG message;
        while (IsWindow(window)) {
            const BOOL next = GetMessageW(&message, NULL, 0, 0);
            if (next <= 0) { if (!next) PostQuitMessage((int)message.wParam); break; }
            if (message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE) break;
            if (!IsDialogMessageW(window, &message)) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        }
        if (IsWindow(window)) DestroyWindow(window);
        if (IsWindow(owner)) { EnableWindow(owner, TRUE); SetActiveWindow(owner); }
    }
    space_mobile_job_free(dialog.job);
    const bool saved = dialog.committed;
    SecureZeroMemory(&dialog, sizeof(dialog));
    return saved;
}
