#include "install_windows.h"
#include "manager_task.h"
#include "setup_account.h"
#include "viewer.h"

#include <roapi.h>
#include <shellapi.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { LANGUAGE = 200, GUIDE, DUO_DOWNLOAD, SECURITY, CONFIGURE, DUO_MANAGER, PAIR, REFRESH, LAUNCH };

typedef struct {
    SpacePath root, data, duo_manager, paired, viewer;
    HWND window, heading, status, actions[9];
    HANDLE configuration, pairing;
    UINT dpi;
    unsigned missing;
    bool english, test;
} Setup;

typedef struct { bool english; wchar_t password[257]; } Password;

static const wchar_t *text(bool english, const wchar_t *zh, const wchar_t *en) { return english ? en : zh; }

static bool plain_file(const wchar_t *path)
{
    const DWORD attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
}

static unsigned inspect(const Setup *setup)
{
    bool compatibility = false;
    SpaceDuo duo = {0};
    if (space_duo_open(&duo, false)) compatibility = space_duo_check(&duo);
    space_duo_close(&duo);
    SpacePath worker;
    SpaceSid account;
    const bool monitor_file = space_known_folder(&worker, &FOLDERID_ProgramData) &&
        space_path_join(&worker, worker.text, L"RobloxSpace\\RobloxSpaceWorker.exe") && plain_file(worker.text);
    const bool have_account = space_account_sid(&account);
    const bool monitor = monitor_file && have_account && space_task_configured(worker.text, &account);
    const bool monitor_unknown = !monitor && monitor_file && have_account && GetLastError() == ERROR_ACCESS_DENIED;
    wchar_t version[32];
    DWORD size = sizeof(version);
    const bool windows = RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
        L"CurrentBuildNumber", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, NULL, version, &size) == ERROR_SUCCESS &&
        wcstol(version, NULL, 10) >= 26100;
    return (!windows ? 1 : 0) | (!space_memory_integrity() ? 2 : 0) | (!plain_file(setup->duo_manager.text) ? 4 : 0) |
        (!compatibility ? 8 : 0) | (!space_account_enabled() ? 16 : 0) |
        (monitor_unknown ? 256 : !monitor ? 32 : 0) |
        (!plain_file(setup->viewer.text) ? 64 : 0) | (!space_paired_profile(setup->paired.text) ? 128 : 0);
}

static INT_PTR CALLBACK password_dialog(HWND window, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_INITDIALOG) {
        Password *secret = (Password *)l;
        SetWindowLongPtrW(window, DWLP_USER, (LONG_PTR)secret);
        SetWindowTextW(window, text(secret->english,L"创建专用 Windows 账户",L"Create the dedicated Windows account"));
        SetDlgItemTextW(window, 110, text(secret->english,L"为 RobloxSpaceBeta 设置密码，稍后在 Duo 中使用同一密码。",
            L"Set a password for RobloxSpaceBeta. Use the same password in Duo."));
        SetDlgItemTextW(window, 111, text(secret->english,L"密码",L"Password"));
        SetDlgItemTextW(window, 113, text(secret->english,L"确认密码",L"Confirm password"));
        SetDlgItemTextW(window, IDOK, text(secret->english,L"创建账户",L"Create account"));
        SetDlgItemTextW(window, IDCANCEL, text(secret->english,L"取消",L"Cancel"));
        SendDlgItemMessageW(window,112,EM_SETLIMITTEXT,256,0);
        SendDlgItemMessageW(window,114,EM_SETLIMITTEXT,256,0);
        return TRUE;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(w) == IDCANCEL)) {
        EndDialog(window, IDCANCEL);
        return TRUE;
    }
    if (message == WM_COMMAND && LOWORD(w) == IDOK) {
        Password *secret = (Password *)GetWindowLongPtrW(window, DWLP_USER);
        wchar_t repeated[257];
        const int entered = GetDlgItemTextW(window,112,secret->password,257);
        const int again = GetDlgItemTextW(window,114,repeated,257);
        const bool accepted = entered > 0 && entered == again && !wcscmp(secret->password,repeated);
        SecureZeroMemory(repeated,sizeof(repeated));
        SetDlgItemTextW(window,112,L"");
        SetDlgItemTextW(window,114,L"");
        if (accepted) EndDialog(window,IDOK);
        else {
            SecureZeroMemory(secret->password,sizeof(secret->password));
            MessageBoxW(window,text(secret->english,L"请输入两次相同的非空密码。",L"Enter the same nonempty password twice."),
                L"Roblox Space",MB_OK | MB_ICONINFORMATION);
        }
        return TRUE;
    }
    return FALSE;
}

static int configure(HINSTANCE instance, const wchar_t *caller, const wchar_t *stamp, bool english)
{
    wchar_t *end;
    const unsigned long pid = wcstoul(caller, &end, 10);
    if (!pid || *end) return ERROR_INVALID_PARAMETER;
    char utc[SPACE_TIMESTAMP_CAPACITY];
    const int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, stamp, -1, utc, sizeof(utc), NULL, NULL);
    SpaceTime started;
    SpaceSid first, current;
    if (count < 2 || !space_parse_utc(utc,(size_t)count-1,&started) || !space_setup_owner(pid,started,&first))
        return ERROR_ACCESS_DENIED;
    Password password = { .english = english };
    int result = ERROR_GEN_FAILURE;
    if (!space_account_enabled()) {
        const INT_PTR answer = DialogBoxParamW(instance,MAKEINTRESOURCEW(101),NULL,password_dialog,(LPARAM)&password);
        if (answer != IDOK) {
            SecureZeroMemory(&password,sizeof(password));
            return ERROR_CANCELLED;
        }
    }
    if (space_setup_owner(pid,started,&current) && EqualSid(first.bytes,current.bytes) &&
        space_provision_workspace(&current,password.password))
        result = 0;
    SecureZeroMemory(&password,sizeof(password));
    if (result)
        MessageBoxW(NULL,text(english,L"专用账户配置未完成。请检查账户和空间是否已关闭。",
            L"The dedicated account could not be prepared. Check the account and close the space first."),
            L"Roblox Space",MB_OK | MB_ICONERROR);
    return result;
}

static void present(Setup *setup)
{
    const wchar_t *zh[] = {L"English",L"安装说明",L"下载 Duo",L"Windows 安全中心",L"准备专用账户",L"打开 Duo Manager",
        L"配对 Moonlight",L"重新检查",L"打开 Roblox 空间"};
    const wchar_t *en[] = {L"简体中文",L"Installation guide",L"Download Duo",L"Windows Security",L"Prepare account",L"Open Duo Manager",
        L"Pair Moonlight",L"Check again",L"Open Roblox Space"};
    SetWindowTextW(setup->window,text(setup->english,L"Roblox 空间 · 首次配置",L"Roblox Space · First Setup"));
    SetWindowTextW(setup->heading,text(setup->english,L"首次配置",L"First Setup"));
    for (int i = 0; i < 9; ++i) SetWindowTextW(setup->actions[i],text(setup->english,zh[i],en[i]));
    const wchar_t *checks_zh[] = {L"Windows 11",L"内存完整性",L"Duo",L"独立工作区",L"专用账户",L"监测器",L"Moonlight",L"配对"};
    const wchar_t *checks_en[] = {L"Windows 11",L"Memory integrity",L"Duo",L"Workspace",L"Dedicated account",L"Monitor",L"Moonlight",L"Pairing"};
    wchar_t details[700] = L"";
    for (unsigned i = 0; i < 8; ++i) {
        wchar_t line[90];
        const bool task_unknown = i == 5 && (setup->missing & 256);
        swprintf(line,90,L"%ls  %ls\r\n",task_unknown ? L"?" : setup->missing & (1u << i) ? L"○" : L"✓",
            task_unknown ? text(setup->english,L"计划任务需管理员权限验证",L"Task needs administrator verification") :
                text(setup->english,checks_zh[i],checks_en[i]));
        wcscat_s(details,700,line);
    }
    SetWindowTextW(setup->status,details);
    EnableWindow(setup->actions[CONFIGURE-LANGUAGE], !setup->configuration);
    EnableWindow(setup->actions[LAUNCH-LANGUAGE], !(setup->missing & 255) && !setup->configuration && !setup->pairing);
}

static bool open_file(Setup *setup, const wchar_t *file)
{
    return (INT_PTR)ShellExecuteW(setup->window,L"open",file,NULL,setup->root.text,SW_SHOWNORMAL) > 32;
}

static bool start_pairing(Setup *setup)
{
    if (setup->pairing || !plain_file(setup->viewer.text) || !space_prepare_pairing(setup->paired.text)) return false;
    MessageBoxW(setup->window,text(setup->english,L"在 Duo Manager 启动 RobloxBeta。在 Moonlight 添加 127.0.0.1:62461，"
        L"将 PIN 输入 Duo 的 Pair New Client。配对后关闭 Moonlight 再重新检查。",
        L"Start RobloxBeta in Duo Manager. Add 127.0.0.1:62461 in Moonlight and enter its PIN in Duo's Pair New Client. Close Moonlight when paired."),
        L"Roblox Space",MB_OK | MB_ICONINFORMATION);
    SpacePath command = {0};
    STARTUPINFOW start = { .cb = sizeof(start) };
    PROCESS_INFORMATION process;
    if (!space_quote_append(command.text,SPACE_PATH_CAPACITY,setup->viewer.text) ||
        !CreateProcessW(setup->viewer.text,command.text,NULL,NULL,FALSE,0,NULL,setup->paired.text,&start,&process)) return false;
    CloseHandle(process.hThread);
    setup->pairing = process.hProcess;
    return true;
}

static bool launch_configure(Setup *setup)
{
    if (setup->configuration) return true;
    SpacePath executable;
    wchar_t arguments[180];
    char at[SPACE_TIMESTAMP_CAPACITY];
    const DWORD pid = GetCurrentProcessId();
    const SpaceTime started = space_process_start(pid);
    if (!started || !space_format_utc(started,true,at) || !space_module_path(&executable) ||
        swprintf(arguments,180,L"--configure %lu %hs %ls",pid,at,setup->english?L"en":L"zh-Hans") < 0)
        return false;
    SHELLEXECUTEINFOW action = { .cbSize = sizeof(action), .fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI,
        .hwnd = setup->window, .lpVerb = L"runas", .lpFile = executable.text, .lpParameters = arguments,
        .lpDirectory = setup->root.text, .nShow = SW_SHOWNORMAL };
    if (!ShellExecuteExW(&action) || !action.hProcess) return GetLastError() == ERROR_CANCELLED;
    setup->configuration = action.hProcess;
    return true;
}

static void act(Setup *setup, int id)
{
    SpacePath path;
    bool ok = true;
    switch (id) {
    case LANGUAGE:
        setup->english = !setup->english;
        if (!setup->test) {
            const char *language = setup->english ? "en" : "zh-Hans";
            ok = space_create_directories(setup->data.text) && space_path_join(&path,setup->data.text,L"ui-language.txt") &&
                space_publish(path.text,language,strlen(language));
        }
        break;
    case GUIDE: ok = space_path_join(&path,setup->root.text,SPACE_INSTALL_GUIDE) && open_file(setup,path.text); break;
    case DUO_DOWNLOAD: ok = open_file(setup,L"https://github.com/DuoStream/Duo/releases/tag/v1.6.0"); break;
    case SECURITY: ok = open_file(setup,L"windowsdefender://coreisolation/"); break;
    case CONFIGURE: ok = launch_configure(setup); break;
    case DUO_MANAGER: ok = open_file(setup,setup->duo_manager.text); break;
    case PAIR: ok = start_pairing(setup); break;
    case REFRESH: setup->missing = inspect(setup); break;
    case LAUNCH:
        if (!(setup->missing & 255) && space_path_join(&path,setup->root.text,L"RobloxSpace.exe") && open_file(setup,path.text)) {
            DestroyWindow(setup->window);
            return;
        }
        ok = false;
        break;
    }
    if (!ok) MessageBoxW(setup->window,text(setup->english,L"操作没有完成。请检查此步骤后重试。",
        L"The action did not complete. Check the current step and try again."),L"Roblox Space",MB_OK | MB_ICONERROR);
    present(setup);
}

static int px(const Setup *setup, int value) { return MulDiv(value,(int)setup->dpi,96); }

static HWND create_control(Setup *setup, const wchar_t *type, int id, int x, int y, int w, int h, DWORD style)
{
    HWND control = CreateWindowW(type,L"",WS_CHILD | WS_VISIBLE | style,px(setup,x),px(setup,y),px(setup,w),px(setup,h),
        setup->window,(HMENU)(INT_PTR)id,GetModuleHandleW(NULL),NULL);
    if (control) SendMessageW(control,WM_SETFONT,(WPARAM)GetStockObject(DEFAULT_GUI_FONT),TRUE);
    return control;
}

static LRESULT CALLBACK setup_window(HWND window, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_NCCREATE) {
        Setup *setup = ((CREATESTRUCTW *)l)->lpCreateParams;
        setup->window = window;
        SetWindowLongPtrW(window,GWLP_USERDATA,(LONG_PTR)setup);
    }
    Setup *setup = (Setup *)GetWindowLongPtrW(window,GWLP_USERDATA);
    if (!setup) return DefWindowProcW(window,message,w,l);
    switch (message) {
    case WM_CREATE:
        setup->heading = create_control(setup,L"STATIC",0,22,20,350,26,0);
        setup->status = create_control(setup,L"STATIC",0,22,60,310,195,0);
        setup->actions[0] = create_control(setup,L"BUTTON",LANGUAGE,438,14,145,32,WS_TABSTOP);
        for (int i = 1; i < 9; ++i)
            setup->actions[i] = create_control(setup,L"BUTTON",LANGUAGE+i,22+((i-1)%3)*190,275+((i-1)/3)*40,178,32,WS_TABSTOP);
        present(setup);
        if (!setup->test) SetTimer(window,1,250,NULL);
        return 0;
    case WM_COMMAND: act(setup,LOWORD(w)); return 0;
    case WM_TIMER: {
        bool refresh = false;
        if (setup->configuration && WaitForSingleObject(setup->configuration,0) == WAIT_OBJECT_0) {
            CloseHandle(setup->configuration); setup->configuration = NULL; refresh = true;
        }
        if (setup->pairing && WaitForSingleObject(setup->pairing,0) == WAIT_OBJECT_0) {
            CloseHandle(setup->pairing); setup->pairing = NULL; refresh = true;
        }
        if (refresh) act(setup,REFRESH);
        return 0;
    }
    case WM_CLOSE: DestroyWindow(window); return 0;
    case WM_DESTROY: KillTimer(window,1); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(window,message,w,l);
}

static int run_setup(HINSTANCE instance, Setup *setup)
{
    const WNDCLASSW type = { .hInstance=instance,.lpszClassName=L"RobloxSpaceFirstSetup",.lpfnWndProc=setup_window,
        .hCursor=LoadCursorW(NULL,IDC_ARROW),.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(1)),.hbrBackground=(HBRUSH)(COLOR_WINDOW+1) };
    if (!RegisterClassW(&type)) return ERROR_GEN_FAILURE;
    setup->dpi = GetDpiForSystem();
    if (!setup->dpi) setup->dpi = 96;
    HWND window = CreateWindowExW(WS_EX_CONTROLPARENT,type.lpszClassName,L"Roblox Space",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,CW_USEDEFAULT,CW_USEDEFAULT,
        px(setup,635),px(setup,455),NULL,NULL,instance,setup);
    if (!window) return ERROR_GEN_FAILURE;
    if (setup->test) {
        setup->english = false; act(setup,LANGUAGE);
        wchar_t label[64];
        GetWindowTextW(setup->heading,label,64);
        DestroyWindow(window);
        return wcscmp(label,L"First Setup") != 0;
    }
    ShowWindow(window,SW_SHOWNORMAL);
    MSG msg;
    BOOL received;
    while ((received=GetMessageW(&msg,NULL,0,0)) > 0) {
        if (!IsDialogMessageW(window,&msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    return received < 0 ? ERROR_GEN_FAILURE : (int)msg.wParam;
}

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE previous, _In_ PWSTR ignored, _In_ int show)
{
    (void)previous; (void)ignored; (void)show;
    int argc;
    wchar_t **args=CommandLineToArgvW(GetCommandLineW(),&argc);
    if (!args || FAILED(RoInitialize(RO_INIT_SINGLETHREADED))) { if (args) LocalFree(args); return ERROR_INVALID_PARAMETER; }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    int result = ERROR_INVALID_PARAMETER;
    if (argc == 5 && !wcscmp(args[1],L"--configure")) {
        result = configure(instance,args[2],args[3],!wcscmp(args[4],L"en"));
    } else if (argc == 1 || (argc == 2 && (!wcscmp(args[1],L"--diagnose") || !wcscmp(args[1],L"--self-test")))) {
        Setup *setup = calloc(1,sizeof(*setup));
        if (setup && space_module_path(&setup->root) && space_path_parent(&setup->root) &&
            space_known_folder(&setup->data,&FOLDERID_LocalAppData) && space_path_join(&setup->data,setup->data.text,L"RobloxSpace") &&
            space_path_join(&setup->paired,setup->data.text,L"PairedClient") &&
            space_path_join(&setup->viewer,setup->root.text,L"runtime\\Moonlight\\Moonlight.exe") &&
            space_known_folder(&setup->duo_manager,&FOLDERID_ProgramFiles) &&
            space_path_join(&setup->duo_manager,setup->duo_manager.text,L"Duo\\DuoManager.exe")) {
            setup->english = space_installer_english();
            setup->test = argc == 2 && !wcscmp(args[1],L"--self-test");
            setup->missing = setup->test ? 0 : inspect(setup);
            result = argc == 2 && !setup->test ? (int)setup->missing : run_setup(instance,setup);
        }
        if (setup) {
            if (setup->configuration) CloseHandle(setup->configuration);
            if (setup->pairing) CloseHandle(setup->pairing);
            free(setup);
        }
    }
    RoUninitialize();
    LocalFree(args);
    return result;
}
