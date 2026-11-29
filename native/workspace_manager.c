#include "host_channel.h"
#include "host_lifecycle.h"
#include "manager_task.h"
#include "restart_budget.h"
#include "space_json.h"

#include <roapi.h>
#include <shellapi.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

typedef struct {
    SpacePath root, shared, worker, source;
    SpaceLifecycle lifecycle;
    SpaceDuo duo;
    SpaceSid account;
    HANDLE host, worker_process;
    DWORD host_session, workspace, worker_pid;
    bool monitoring;
} Manager;

static const wchar_t *const worker_images[] = { L"RobloxSpaceWorker.exe" };
static const wchar_t *const game_images[] = { L"RobloxPlayerBeta.exe", L"RobloxPlayerLauncher.exe",
    L"RobloxPlayerInstaller.exe", L"RobloxCrashHandler.exe" };

static bool continuing(const Manager *manager)
{
    SpacePath path;
    return WaitForSingleObject(manager->host, 0) == WAIT_TIMEOUT &&
        space_lifecycle_path(&manager->lifecycle, SPACE_EXIT_MARKER, &path) &&
        GetFileAttributesW(path.text) == INVALID_FILE_ATTRIBUTES;
}

static bool mark(const Manager *manager, const wchar_t *prefix, const char *action, bool ok,
    const char *error, DWORD worker_pid, int elapsed)
{
    SpacePath path;
    if (!space_lifecycle_path(&manager->lifecycle, prefix, &path))
        return false;
    SpaceMessage message = { .ok = ok, .worker_pid = worker_pid, .x = elapsed };
    strcpy_s(message.id, sizeof(message.id), manager->lifecycle.id);
    strcpy_s(message.action, sizeof(message.action), action);
    strcpy_s(message.error, sizeof(message.error), error);
    SpaceBytes json;
    if (!space_message_write(&message, &json))
        return false;
    const bool written = space_publish(path.text, json.data, json.size);
    space_bytes_free(&json);
    return written;
}

static bool mark_ready(const Manager *manager)
{
    SpacePath path;
    char at[SPACE_TIMESTAMP_CAPACITY];
    if (!space_lifecycle_path(&manager->lifecycle, L"space-startup-ready-", &path) ||
        !space_format_utc(space_utc_now(), true, at))
        return false;
    SpaceJson *json = space_json_create();
    if (!json)
        return false;
    SpaceBytes text = {0};
    const bool ok = space_json_set_text(json, L"Id", manager->lifecycle.id) &&
        space_json_set_number(json, L"Session", manager->workspace) && space_json_set_text(json, L"At", at) &&
        space_json_serialize(json, &text) && space_publish(path.text, text.data, text.size);
    space_bytes_free(&text);
    space_json_free(json);
    return ok;
}

static void log_startup_error(const Manager *manager, const char *message)
{
    SpacePath path;
    if (space_path_join(&path, manager->shared.text, L"space-startup-error"))
        space_publish(path.text, message, strlen(message));
}

static bool wait_workspace(Manager *manager)
{
    const uint64_t deadline = GetTickCount64() + 87000;
    while (continuing(manager) && GetTickCount64() < deadline) {
        if (!manager->workspace && !space_duo_find_workspace(&manager->duo, manager->host_session,
            &manager->account, true, &manager->workspace))
            return false;
        if (manager->workspace && space_stream_ready())
            return true;
        Sleep(180);
    }
    return false;
}

static bool worker_ready(Manager *manager, SpaceTime minimum)
{
    SpacePath path;
    SpaceBytes data;
    if (!space_path_join(&path, manager->shared.text, L"worker-status") ||
        !space_read_state(path.text, 4096, &data))
        return false;
    const char *text = data.data;
    const SpaceField stamp = space_field(text, "at");
    const SpaceField monitoring = space_field(text, "monitoring");
    SpaceTime at = 0;
    DWORD pid;
    const bool valid = space_field_dword(space_field(text, "pid"), &pid) &&
        space_status_matches(text, manager->workspace, pid, space_utc_now()) &&
        space_field_equal(space_field(text, "ui"), "2") && space_field_equal(space_field(text, "notifications"), "1") &&
        (space_field_equal(monitoring, "True") || space_field_equal(monitoring, "False")) &&
        space_parse_utc(stamp.data, stamp.length, &at) && at >= minimum &&
        space_verify_process(pid, manager->workspace, manager->worker.text, &manager->account);
    if (!valid) {
        space_bytes_free(&data);
        return false;
    }
    const SpaceTime started = space_process_start(pid);
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if ((started && at + SPACE_SECOND < started) || (process && WaitForSingleObject(process, 0) != WAIT_TIMEOUT)) {
        if (process) CloseHandle(process);
        space_bytes_free(&data);
        return false;
    }
    manager->monitoring = space_field_equal(monitoring, "True");
    manager->worker_pid = pid;
    if (manager->worker_process) CloseHandle(manager->worker_process);
    manager->worker_process = process;
    space_bytes_free(&data);
    return true;
}

typedef struct {
    const Manager *manager;
    const wchar_t *expected;
    bool present, failed;
} ProcessCheck;

static bool note_process(void *context, DWORD pid)
{
    (void)pid;
    ((ProcessCheck *)context)->present = true;
    return false;
}

static bool worker_file_verified(void *context, DWORD pid)
{
    ProcessCheck *check = context;
    check->present = true;
    if (!space_verify_process(pid, check->manager->workspace, check->expected, &check->manager->account)) {
        check->failed = true;
        return false;
    }
    return true;
}

static bool stop_process(void *context, DWORD pid)
{
    ProcessCheck *check = context;
    check->present = true;
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
    if (!handle)
        return true;
    SpacePath image;
    DWORD session;
    const bool owned = ProcessIdToSessionId(pid, &session) && session == check->manager->workspace &&
        space_process_has_user(handle, &check->manager->account) && space_process_image(handle, &image);
    if (owned) {
        bool matches = check->expected && space_wide_equal(image.text, check->expected);
        if (!check->expected) {
            const wchar_t *name = space_path_name(image.text);
            for (size_t i = 0; i < sizeof(game_images) / sizeof(game_images[0]); ++i)
                if (space_wide_equal(name, game_images[i])) { matches = true; break; }
        }
        if (matches && WaitForSingleObject(handle, 0) == WAIT_TIMEOUT) {
            TerminateProcess(handle, 0);
            check->failed = WaitForSingleObject(handle, 1500) != WAIT_OBJECT_0;
        }
    }
    CloseHandle(handle);
    return !check->failed;
}

static bool for_worker(const Manager *manager, SpaceProcessVisitor visit, ProcessCheck *check)
{
    return space_each_workspace_process(manager->workspace, worker_images, 1, &manager->account, visit, check);
}

static bool stop_worker(const Manager *manager)
{
    ProcessCheck check = { .manager = manager, .expected = manager->worker.text };
    if (!for_worker(manager, worker_file_verified, &check) || check.failed)
        return false;
    if (check.present) {
        SpaceChannel channel = { .folder = manager->shared.text };
        SpaceClickControl click = {0};
        if (space_channel_click(&channel, &click, false)) {
            const uint64_t deadline = GetTickCount64() + 650;
            do {
                SpaceBytes status;
                if (space_channel_status(&channel, manager->workspace, manager->worker_pid, space_utc_now(), &status)) {
                    space_channel_click_status(&click, status.data);
                    space_bytes_free(&status);
                    if (!click.pending && !click.locked)
                        break;
                }
                Sleep(40);
            } while (GetTickCount64() < deadline);
        }
    }
    if (!space_task_stop(manager->worker.text, &manager->account) ||
        !for_worker(manager, stop_process, &check) || check.failed)
        return false;
    check.present = false;
    return for_worker(manager, note_process, &check) && !check.present;
}

static bool prepare_worker(Manager *manager, bool monitoring)
{
    if (space_programs_equal(manager->source.text, manager->worker.text) && worker_ready(manager, 0))
        return true;
    if (!continuing(manager) || !stop_worker(manager) || !continuing(manager) ||
        !space_install_worker(manager->source.text, manager->worker.text) || !continuing(manager))
        return false;
    SpacePath state;
    const char *mode = monitoring ? "active" : "paused";
    if (!space_path_join(&state, manager->shared.text, L"worker-start-mode") ||
        !space_publish(state.text, mode, strlen(mode)) ||
        !space_path_join(&state, manager->shared.text, L"worker-recovery-scope") ||
        !space_publish(state.text, manager->lifecycle.id, strlen(manager->lifecycle.id)))
        return false;
    const SpaceTime requested = space_utc_now() - SPACE_SECOND;
    if (!continuing(manager) || !space_task_start(manager->worker.text, manager->workspace, &manager->account))
        return false;
    const uint64_t deadline = GetTickCount64() + 20000;
    do {
        if (!continuing(manager)) return false;
        if (worker_ready(manager, requested)) return true;
        Sleep(100);
    } while (GetTickCount64() < deadline);
    return false;
}

static bool mark_worker(const Manager *manager, const char *state, bool ok)
{
    return mark(manager, L"space-components-ready-", state, ok, "", ok ? manager->worker_pid : 0, 0);
}

static void remove_old_checkpoints(const Manager *manager)
{
    static const wchar_t pattern[] = L"worker-reconnect-*";
    const size_t prefix = (sizeof(pattern) / sizeof(pattern[0])) - 2;
    SpacePath path;
    if (!space_path_join(&path, manager->shared.text, pattern))
        return;
    WIN32_FIND_DATAW file;
    HANDLE search = FindFirstFileW(path.text, &file);
    if (search == INVALID_HANDLE_VALUE)
        return;
    do {
        if (file.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT) ||
            wcslen(file.cFileName) != prefix + SPACE_ID_CAPACITY - 1)
            continue;
        char id[SPACE_ID_CAPACITY];
        const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, file.cFileName + prefix,
            -1, id, sizeof(id), NULL, NULL);
        if (size == SPACE_ID_CAPACITY && space_valid_id(id) && strcmp(id, manager->lifecycle.id) &&
            space_path_join(&path, manager->shared.text, file.cFileName))
            DeleteFileW(path.text);
    } while (FindNextFileW(search, &file));
    FindClose(search);
}

static void supervise_worker(Manager *manager)
{
    SpaceChannel channel = { .folder = manager->shared.text };
    SpaceRestartBudget retries = {0};
    uint64_t healthy_since = GetTickCount64(), last_status = healthy_since, next_status = 0;
    bool recovering = false;
    while (continuing(manager)) {
        const uint64_t now = GetTickCount64();
        const bool exited = manager->worker_process && WaitForSingleObject(manager->worker_process, 0) != WAIT_TIMEOUT;
        if (manager->worker_pid && (now >= next_status || exited)) {
            SpaceBytes status;
            bool read_ok = false;
            if (space_channel_status(&channel, manager->workspace, manager->worker_pid, space_utc_now(), &status)) {
                last_status = now;
                read_ok = true;
                const SpaceField value = space_field(status.data, "monitoring");
                if (space_field_equal(value, "True") || space_field_equal(value, "False"))
                    manager->monitoring = space_field_equal(value, "True");
                space_bytes_free(&status);
            }
            next_status = now + (read_ok ? 1000 : 250);
        }
        if (manager->worker_pid && !exited && now - last_status < 12000) {
            if (now - healthy_since >= 30000)
                retries = (SpaceRestartBudget){0};
        } else if (retries.attempts < 3) {
            if (!recovering) {
                recovering = true;
                mark_worker(manager, "monitor-recovering", false);
            }
            if (space_restart_take(&retries, now, 3, 2000)) {
                if (manager->worker_process) CloseHandle(manager->worker_process);
                manager->worker_process = NULL;
                manager->worker_pid = 0;
                if (prepare_worker(manager, manager->monitoring)) {
                    healthy_since = last_status = GetTickCount64();
                    recovering = false;
                    mark_worker(manager, "components-ready", true);
                }
            }
        } else if (recovering) {
            recovering = false;
            mark_worker(manager, "monitor-unavailable", false);
        }
        Sleep(150);
    }
}

static void request_worker_exit(const Manager *manager)
{
    if (!space_verify_process(manager->worker_pid, manager->workspace, manager->worker.text, &manager->account))
        return;
    SpaceChannel channel = { .folder = manager->shared.text };
    SpaceMessage message = { .action = "shutdown-fast" };
    if (!space_channel_begin(&channel, &message, space_utc_now() + 3 * SPACE_SECOND))
        return;
    const uint64_t limit = GetTickCount64() + 3000;
    while (GetTickCount64() < limit && !space_channel_reply(&channel, space_utc_now(), &message))
        Sleep(40);
}

static bool stop_games(const Manager *manager)
{
    const uint64_t limit = GetTickCount64() + 10000;
    do {
        ProcessCheck check = { .manager = manager };
        if (!space_each_workspace_process(manager->workspace, game_images,
            sizeof(game_images) / sizeof(game_images[0]), &manager->account, stop_process, &check) || check.failed)
            return false;
        if (!check.present)
            return true;
        Sleep(100);
    } while (GetTickCount64() < limit);
    return false;
}

static bool cleanup(Manager *manager, SpaceExit mode)
{
    DWORD current;
    if (!space_duo_check(&manager->duo) || !space_duo_find_workspace(&manager->duo, manager->host_session,
        &manager->account, false, &current) || (current && manager->workspace && manager->workspace != current))
        return false;
    if (!manager->workspace) manager->workspace = current;
    if (manager->workspace && !current && !space_duo_verify_desktop(manager->workspace, &manager->account))
        return false;
    bool worker = true, games = true;
    if (manager->workspace) {
        request_worker_exit(manager);
        worker = stop_worker(manager);
        games = stop_games(manager);
        SpacePath checkpoint;
        if (worker && space_lifecycle_path(&manager->lifecycle, L"worker-reconnect-", &checkpoint))
            DeleteFileW(checkpoint.text);
    }
    const bool duo = mode == SPACE_EXIT_KEEP_DUO || (space_duo_stop(&manager->duo) &&
        space_duo_close_residual(&manager->duo, manager->workspace));
    return worker && games && duo;
}

static bool validate_host(Manager *manager, const wchar_t *pid_text, const wchar_t *id, const wchar_t *timestamp)
{
    DWORD pid = 0;
    char stamp[SPACE_TIMESTAMP_CAPACITY];
    const int stamp_length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, timestamp, -1, stamp, sizeof(stamp), NULL, NULL);
    if (wcslen(id) != SPACE_ID_CAPACITY - 1 || stamp_length <= 1)
        return false;
    for (size_t i = 0; i < SPACE_ID_CAPACITY - 1; ++i) {
        if (id[i] > 127) return false;
        manager->lifecycle.id[i] = (char)id[i];
    }
    for (const wchar_t *ch = pid_text; *ch; ++ch) {
        const unsigned value = (unsigned)(*ch - L'0');
        if (value > 9 || pid > (MAXDWORD - value) / 10) return false;
        pid = pid * 10 + value;
    }
    SpaceTime expected;
    SpacePath actual, host_app;
    if (!pid || !space_valid_id(manager->lifecycle.id) ||
        !space_parse_utc(stamp, (size_t)stamp_length - 1, &expected) ||
        !space_path_join(&host_app, manager->root.text, L"RobloxSpace.exe"))
        return false;
    manager->host = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    return manager->host && space_process_start(pid) == expected &&
        ProcessIdToSessionId(pid, &manager->host_session) && manager->host_session &&
        space_process_image(manager->host, &actual) && space_wide_equal(actual.text, host_app.text);
}

static int manage(Manager *manager, bool cleanup_only)
{
    HANDLE owner = CreateMutexW(NULL, FALSE, L"Global\\RobloxSpaceDuoLifecycle");
    if (!owner)
        return ERROR_ACCESS_DENIED;
    const DWORD wait = WaitForSingleObject(owner, 0);
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) {
        CloseHandle(owner);
        return ERROR_BUSY;
    }
    const char *failure = "";
    bool owned = false, ready = false;
    log_startup_error(manager, "");
    mark(manager, L"space-startup-stage-", "protection", true, "", 0, 0);
    if (!space_memory_integrity()) failure = "请启用 Windows 安全中心的「内存完整性」，重启后再启动 Duo。";
    else if (!space_account_sid(&manager->account) || !space_duo_open(&manager->duo, true) ||
        !space_duo_check(&manager->duo) || !space_duo_find_workspace(&manager->duo, manager->host_session,
            &manager->account, false, &manager->workspace))
        failure = "Duo 的工作区账户、服务或配置未能通过检查。";
    else {
        owned = true;
        if (!cleanup_only && continuing(manager)) {
            remove_old_checkpoints(manager);
            if (!space_duo_enable() || !space_duo_start(&manager->duo) || !wait_workspace(manager) || !mark_ready(manager))
                failure = "无法启动或验证 Duo 工作区。";
            else if (!prepare_worker(manager, true))
                failure = "工作区监测器未报告已就绪。";
            else if ((ready = mark_worker(manager, "components-ready", true)))
                supervise_worker(manager);
            else
                failure = "无法发布工作区就绪状态。";
        }
    }
    if (*failure) log_startup_error(manager, failure);
    bool closed = false;
    if (owned) {
        SpaceExit mode = SPACE_EXIT_ALL;
        SpacePath marker;
        SpaceBytes request;
        if (ready && space_lifecycle_path(&manager->lifecycle, SPACE_EXIT_MARKER, &marker) &&
            space_read_state(marker.text, 64, &request)) {
            mode = space_parse_exit(request.data);
            space_bytes_free(&request);
        }
        const uint64_t started = GetTickCount64();
        closed = cleanup(manager, mode);
        mark(manager, L"space-components-result-", mode == SPACE_EXIT_ALL ? "components-stopped" : "workspace-kept",
            closed, closed ? "" : "部分空间组件未能确认退出。", 0, (int)(GetTickCount64() - started));
    } else {
        mark(manager, L"space-components-result-", "components-not-owned", !cleanup_only && !*failure, failure, 0, 0);
    }
    ReleaseMutex(owner);
    CloseHandle(owner);
    return closed && !*failure ? 0 : ERROR_GEN_FAILURE;
}

#ifdef SPACE_MANAGER_SELF_TEST
static bool manager_self_test(Manager *manager)
{
    wchar_t temp[MAX_PATH], directory[MAX_PATH];
    const DWORD length = GetTempPathW(MAX_PATH, temp);
    if (!length || length >= MAX_PATH || !GetTempFileNameW(temp, L"rbm", 0, directory) ||
        !DeleteFileW(directory) || !CreateDirectoryW(directory, NULL))
        return false;

    HANDLE host = CreateEventW(NULL, TRUE, FALSE, NULL);
    manager->host = manager->lifecycle.owner = host;
    manager->lifecycle.folder = directory;
    DWORD session = 0;
    SpaceMessage reply;
    SpaceWorkspaceReady ready;
    SpacePath marker;
    SpaceBytes cancel = {0};
    bool ok = host && space_new_id(manager->lifecycle.id) &&
        ProcessIdToSessionId(GetCurrentProcessId(), &session);
    if (ok) {
        manager->workspace = session == 1 ? 2 : 1;
        manager->worker_pid = 42;
        ok = continuing(manager) && SetEvent(host) && !continuing(manager) && ResetEvent(host) &&
            mark_ready(manager) && space_lifecycle_ready(&manager->lifecycle, space_utc_now(), &ready) &&
            ready.session == manager->workspace &&
            mark_worker(manager, "monitor-recovering", false) &&
            space_lifecycle_message(&manager->lifecycle, L"space-components-ready-", &reply) &&
            !reply.ok && !reply.worker_pid && !strcmp(reply.action, "monitor-recovering") &&
            mark_worker(manager, "components-ready", true) &&
            space_lifecycle_message(&manager->lifecycle, L"space-components-ready-", &reply) &&
            reply.ok && reply.worker_pid == 42 && !strcmp(reply.action, "components-ready") &&
            space_lifecycle_stop(&manager->lifecycle, SPACE_EXIT_KEEP_DUO) && !continuing(manager) &&
            space_lifecycle_path(&manager->lifecycle, SPACE_EXIT_MARKER, &marker) &&
            space_read_state(marker.text, 64, &cancel) && cancel.data &&
            space_parse_exit(cancel.data) == SPACE_EXIT_KEEP_DUO &&
            mark(manager, L"space-components-result-", "workspace-kept", true, "", 0, 12) &&
            space_lifecycle_message(&manager->lifecycle, L"space-components-result-", &reply) &&
            space_exit_confirmed(SPACE_EXIT_KEEP_DUO, &reply) && reply.x == 12;
    }
    space_bytes_free(&cancel);
    if (host) {
        SetEvent(host);
        space_lifecycle_forget(&manager->lifecycle);
        manager->host = NULL;
    }
    return RemoveDirectoryW(directory) && ok;
}
#endif

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE previous, _In_ PWSTR arguments, _In_ int show)
{
    (void)instance; (void)previous; (void)arguments; (void)show;
    int count;
    wchar_t **args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!args)
        return ERROR_INVALID_PARAMETER;
    int result = ERROR_INVALID_PARAMETER;
    if (FAILED(RoInitialize(RO_INIT_MULTITHREADED))) {
        LocalFree(args);
        return ERROR_GEN_FAILURE;
    }
    Manager *manager = calloc(1, sizeof(*manager));
    if (!manager) {
        result = ERROR_OUTOFMEMORY;
#ifdef SPACE_MANAGER_SELF_TEST
    } else if (count == 2 && !wcscmp(args[1], L"--self-test")) {
        result = manager_self_test(manager) ? 0 : ERROR_GEN_FAILURE;
#endif
    } else if (count == 2 && !wcscmp(args[1], L"--diagnose")) {
        result = space_memory_integrity() && space_account_sid(&manager->account) &&
            space_duo_open(&manager->duo, false) && space_duo_check(&manager->duo) ? 0 : ERROR_BAD_CONFIGURATION;
    } else if (count == 5 && (!wcscmp(args[1], L"--manage") || !wcscmp(args[1], L"--cleanup"))) {
        result = ERROR_ACCESS_DENIED;
        if (space_is_elevated() && space_module_path(&manager->root) && space_path_parent(&manager->root) &&
            space_known_folder(&manager->shared, &FOLDERID_ProgramData) &&
            space_path_join(&manager->shared, manager->shared.text, L"RobloxSpace") &&
            space_path_join(&manager->worker, manager->shared.text, L"RobloxSpaceWorker.exe") &&
            space_path_join(&manager->source, manager->root.text, L"RobloxSpaceWorker.exe") &&
            validate_host(manager, args[2], args[3], args[4])) {
            const DWORD attrs = GetFileAttributesW(manager->shared.text);
            if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) &&
                !(attrs & FILE_ATTRIBUTE_REPARSE_POINT)) {
                manager->lifecycle.folder = manager->shared.text;
                result = manage(manager, !wcscmp(args[1], L"--cleanup"));
            }
        }
    }
    if (manager) {
        if (manager->worker_process) CloseHandle(manager->worker_process);
        if (manager->host) CloseHandle(manager->host);
        space_duo_close(&manager->duo);
        free(manager);
    }
    RoUninitialize();
    LocalFree(args);
    return result;
}
