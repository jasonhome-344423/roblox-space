#include "install_windows.h"
#include "installer_resources.h"
#include "build_identity.h"

#include <commctrl.h>
#include <roapi.h>
#include <shellapi.h>
#include <wchar.h>

typedef struct {
    SpacePath target;
    HWND window;
    bool english, silent, portable, no_icons, test, busy, installed;
} Options;

static const wchar_t *tr(const Options *o, const wchar_t *zh, const wchar_t *en) { return o->english ? en : zh; }
static void text(Options *o, int id, const wchar_t *zh, const wchar_t *en)
{
    SetDlgItemTextW(o->window, id, tr(o, zh, en));
}

static void refresh(Options *o)
{
    SetWindowTextW(o->window, tr(o, L"Roblox 空间 · 安装 " SPACE_PRODUCT_VERSION_W,
        L"Roblox Space · Setup " SPACE_PRODUCT_VERSION_W));
    text(o, IDC_INSTALL_TITLE, L"安装 Roblox 空间", L"Install Roblox Space");
    text(o, IDC_INSTALL_LANGUAGE_LABEL, L"语言", L"Language");
    text(o, IDC_INSTALL_INTRO, L"包含 Roblox 空间及 Moonlight 便携组件。已有通知与配对资料会保留。首次安装请阅读安装说明。",
        L"Includes Roblox Space and portable Moonlight. Existing pairing and phone alert settings are kept. Read the guide for first-time setup.");
    text(o, IDC_INSTALL_LOCATION, L"安装位置", L"Install location");
    text(o, IDC_INSTALL_BROWSE, L"选择目录", L"Browse");
    text(o, IDC_INSTALL_SHORTCUTS, L"创建桌面和开始菜单入口", L"Create desktop and Start menu shortcuts");
    text(o, IDC_INSTALL_FIRST_SETUP, L"安装完成后打开首次配置", L"Open First Setup after installation");
    text(o, IDC_INSTALL_CREDIT, L"由 ChatGPT 完全制作", L"Made entirely by ChatGPT");
    text(o, IDOK, o->installed ? L"完成" : L"开始安装", o->installed ? L"Finish" : L"Install");
    text(o, IDCANCEL, L"取消", L"Cancel");
}

static bool register_finish(void *context, const wchar_t *folder)
{
    const Options *o = context;
    return o->portable || (space_migrate_settings() && space_install_register(folder, !o->no_icons));
}

static void progress(void *context, size_t completed, size_t total)
{
    Options *o = context;
    if (!o->window || !total) return;
    SendDlgItemMessageW(o->window, IDC_INSTALL_PROGRESS, PBM_SETPOS, completed * 100 / total, 0);
    UpdateWindow(o->window);
}

static bool perform(Options *o)
{
    HANDLE lock = space_install_lock();
    if (!lock) return false;
    const void *payload;
    size_t size;
    const bool ok = space_supported_windows() && (o->portable || space_install_stopped(o->target.text)) &&
        space_package_resource(NULL, &payload, &size) &&
        space_install_files(o->target.text, payload, size, progress, register_finish, o);
    CloseHandle(lock);
    return ok;
}

static void browse(Options *o)
{
    BROWSEINFOW options = { .hwndOwner = o->window, .lpszTitle = tr(o,L"选择安装目录",L"Choose an installation folder"),
        .ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE };
    PIDLIST_ABSOLUTE item = SHBrowseForFolderW(&options);
    if (item) {
        wchar_t path[MAX_PATH];
        if (SHGetPathFromIDListW(item, path)) SetDlgItemTextW(o->window, IDC_INSTALL_PATH, path);
        CoTaskMemFree(item);
    }
}

static INT_PTR CALLBACK dialog(HWND window, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_INITDIALOG) {
        Options *o = (Options *)l;
        o->window = window;
        SetWindowLongPtrW(window, DWLP_USER, (LONG_PTR)o);
        SendDlgItemMessageW(window, IDC_INSTALL_LANGUAGE, CB_ADDSTRING, 0, (LPARAM)L"English");
        SendDlgItemMessageW(window, IDC_INSTALL_LANGUAGE, CB_ADDSTRING, 0, (LPARAM)L"简体中文");
        SendDlgItemMessageW(window, IDC_INSTALL_LANGUAGE, CB_SETCURSEL, o->english ? 0 : 1, 0);
        SetDlgItemTextW(window, IDC_INSTALL_PATH, o->target.text);
        CheckDlgButton(window, IDC_INSTALL_SHORTCUTS, o->portable || o->no_icons ? BST_UNCHECKED : BST_CHECKED);
        CheckDlgButton(window, IDC_INSTALL_FIRST_SETUP, o->portable ? BST_UNCHECKED : BST_CHECKED);
        EnableWindow(GetDlgItem(window, IDC_INSTALL_SHORTCUTS), !o->portable);
        EnableWindow(GetDlgItem(window, IDC_INSTALL_FIRST_SETUP), !o->portable);
        SendDlgItemMessageW(window, IDC_INSTALL_PROGRESS, PBM_SETRANGE32, 0, 100);
        refresh(o);
        if (o->test) {
            o->english = true;
            refresh(o);
            wchar_t title[64];
            GetDlgItemTextW(window, IDOK, title, 64);
            EndDialog(window, !wcscmp(title, L"Install") && GetDlgItem(window, IDC_INSTALL_LANGUAGE) ? 0 : 1);
        }
        return TRUE;
    }
    Options *o = (Options *)GetWindowLongPtrW(window, DWLP_USER);
    if (!o) return FALSE;
    if (message == WM_CLOSE && !o->busy) { EndDialog(window, o->installed ? 0 : ERROR_CANCELLED); return TRUE; }
    if (message != WM_COMMAND || o->busy) return FALSE;
    switch (LOWORD(w)) {
    case IDC_INSTALL_LANGUAGE:
        if (HIWORD(w) == CBN_SELCHANGE) {
            o->english = SendDlgItemMessageW(window, IDC_INSTALL_LANGUAGE, CB_GETCURSEL, 0, 0) == 0;
            refresh(o);
        }
        return TRUE;
    case IDCANCEL: EndDialog(window, o->installed ? 0 : ERROR_CANCELLED); return TRUE;
    case IDC_INSTALL_BROWSE: browse(o); return TRUE;
    case IDOK:
        if (o->installed) { EndDialog(window, 0); return TRUE; }
        GetDlgItemTextW(window, IDC_INSTALL_PATH, o->target.text, SPACE_PATH_CAPACITY);
        o->no_icons = IsDlgButtonChecked(window, IDC_INSTALL_SHORTCUTS) != BST_CHECKED;
        o->busy = true;
        EnableWindow(GetDlgItem(window, IDOK), FALSE);
        text(o, IDC_INSTALL_STATUS, L"正在校验并安装…", L"Verifying and installing…");
        o->installed = perform(o);
        o->busy = false;
        EnableWindow(GetDlgItem(window, IDOK), TRUE);
        if (!o->installed) {
            text(o, IDC_INSTALL_STATUS, L"安装失败。请关闭空间并检查安装目录。", L"Setup failed. Close Roblox Space and check the folder.");
            return TRUE;
        }
        text(o, IDC_INSTALL_STATUS, L"安装完成。", L"Installation complete.");
        refresh(o);
        if (!o->portable && IsDlgButtonChecked(window, IDC_INSTALL_FIRST_SETUP) == BST_CHECKED) {
            SpacePath first;
            if (!space_path_join(&first, o->target.text, L"FirstSetup.exe") ||
                (INT_PTR)ShellExecuteW(window,L"open",first.text,NULL,o->target.text,SW_SHOWNORMAL) <= 32)
                text(o, IDC_INSTALL_STATUS, L"已安装。请从开始菜单打开首次配置。", L"Installed. Open First Setup from the Start menu.");
        }
        return TRUE;
    }
    return FALSE;
}

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE previous, _In_ PWSTR ignored, _In_ int show)
{
    (void)previous; (void)ignored; (void)show;
    Options options = { .english = space_installer_english() };
    int count;
    wchar_t **args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!args) return ERROR_INVALID_PARAMETER;
    bool valid = true;
    for (int i = 1; valid && i < count; ++i) {
        const wchar_t *arg = args[i];
        if (!wcscmp(arg,L"/VERYSILENT") || !wcscmp(arg,L"/SILENT")) options.silent = true;
        else if (!wcscmp(arg,L"/PORTABLE")) options.portable = true;
        else if (!wcscmp(arg,L"/NOICONS")) options.no_icons = true;
        else if (!wcscmp(arg,L"/LANG=en")) options.english = true;
        else if (!wcscmp(arg,L"/LANG=zh-Hans")) options.english = false;
        else if (!wcscmp(arg,L"--self-test")) options.test = true;
        else if (!wcscmp(arg,L"/NORESTART")) {}
        else if (!wcsncmp(arg,L"/DIR=",5)) valid = space_path_join(&options.target, arg + 5, L"");
        else valid = false;
    }
    LocalFree(args);
    if (!valid || (!options.target.text[0] && (options.portable || !space_default_install(&options.target)))) return ERROR_INVALID_PARAMETER;
    if (FAILED(RoInitialize(RO_INIT_SINGLETHREADED))) return ERROR_GEN_FAILURE;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    INITCOMMONCONTROLSEX controls = { .dwSize = sizeof(controls), .dwICC = ICC_PROGRESS_CLASS };
    InitCommonControlsEx(&controls);
    int result = options.silent ? (perform(&options) ? 0 : ERROR_GEN_FAILURE) :
        (int)DialogBoxParamW(instance, MAKEINTRESOURCEW(IDD_INSTALLER), NULL, dialog, (LPARAM)&options);
    RoUninitialize();
    return result;
}
