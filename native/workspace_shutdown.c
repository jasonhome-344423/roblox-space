#include "workspace_shutdown.h"

#include <stdlib.h>

static const wchar_t *const images[] = {
    L"RobloxPlayerBeta.exe", L"RobloxPlayerLauncher.exe", L"RobloxPlayerInstaller.exe", L"RobloxCrashHandler.exe"
};

typedef struct {
    DWORD pid;
    HANDLE handle;
    uint64_t deadline;
} Client;

struct SpaceShutdown {
    DWORD session;
    bool fast;
    uint64_t started;
    uint64_t quiet_since;
    uint64_t next_poll;
    Client *clients;
    size_t count;
    size_t capacity;
};

SpaceShutdown *space_shutdown_create(DWORD session, bool fast, uint64_t now)
{
    SpaceShutdown *shutdown = calloc(1, sizeof(*shutdown));
    if (shutdown) {
        shutdown->session = session;
        shutdown->fast = fast;
        shutdown->started = shutdown->quiet_since = now;
    }
    return shutdown;
}

void space_shutdown_free(SpaceShutdown *shutdown)
{
    if (!shutdown)
        return;
    for (size_t i = 0; i < shutdown->count; ++i) {
        /* track_game initializes each Client before adding it to count. */
#ifdef _MSC_VER
#pragma warning(suppress: 6001)
#endif
        CloseHandle(shutdown->clients[i].handle);
    }
    free(shutdown->clients);
    free(shutdown);
}

static bool eligible(HANDLE process, DWORD pid, DWORD session)
{
    SpacePath path;
    DWORD current, length = SPACE_PATH_CAPACITY;
    if (!ProcessIdToSessionId(pid, &current) || current != session ||
        !QueryFullProcessImageNameW(process, 0, path.text, &length))
        return false;
    const wchar_t *name = space_path_name(path.text);
    for (size_t i = 0; i < sizeof(images) / sizeof(images[0]); ++i)
        if (space_wide_equal(name, images[i]))
            return true;
    return false;
}

typedef struct {
    SpaceShutdown *shutdown;
    uint64_t now;
    bool found;
    bool failed;
} Scan;

static bool track_game(void *context, DWORD pid)
{
    Scan *scan = context;
    SpaceShutdown *shutdown = scan->shutdown;
    scan->found = true;
    for (size_t i = 0; i < shutdown->count; ++i)
        if (shutdown->clients[i].pid == pid)
            return true;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
    if (!process)
        return true;
    if (!eligible(process, pid, shutdown->session)) {
        CloseHandle(process);
        return true;
    }
    if (shutdown->count == shutdown->capacity) {
        if (shutdown->capacity > SIZE_MAX / sizeof(Client) / 2) {
            CloseHandle(process);
            scan->failed = true;
            return false;
        }
        const size_t capacity = shutdown->capacity ? shutdown->capacity * 2 : 8;
        Client *next = realloc(shutdown->clients, sizeof(*next) * capacity);
        if (!next) {
            CloseHandle(process);
            scan->failed = true;
            return false;
        }
        shutdown->clients = next;
        shutdown->capacity = capacity;
    }
    if (!shutdown->fast) {
        HWND window = space_main_window(pid);
        DWORD window_pid;
        if (window && GetWindowThreadProcessId(window, &window_pid) && window_pid == pid &&
            WaitForSingleObject(process, 0) == WAIT_TIMEOUT)
            PostMessageW(window, WM_CLOSE, 0, 0);
    }
    shutdown->clients[shutdown->count++] = (Client){ pid, process, shutdown->fast ? scan->now : scan->now + 3000 };
    return true;
}

SpaceShutdownResult space_shutdown_poll(SpaceShutdown *shutdown, uint64_t now)
{
    DWORD session;
    if (!space_workspace_session() || !ProcessIdToSessionId(GetCurrentProcessId(), &session) ||
        session != shutdown->session || now - shutdown->started >= 30000)
        return SPACE_SHUTDOWN_FAILED;
    if (now < shutdown->next_poll)
        return SPACE_SHUTDOWN_PENDING;
    shutdown->next_poll = now + 150;
    for (size_t i = 0; i < shutdown->count;) {
        Client *client = &shutdown->clients[i];
        /* The active prefix contains only initialized Client entries. */
#ifdef _MSC_VER
#pragma warning(suppress: 6001)
#endif
        if (WaitForSingleObject(client->handle, 0) == WAIT_OBJECT_0) {
            CloseHandle(client->handle);
            *client = shutdown->clients[--shutdown->count];
        } else {
            ++i;
        }
    }
    Scan scan = { shutdown, now, shutdown->count > 0, false };
    for (size_t i = 0; i < sizeof(images) / sizeof(images[0]); ++i)
        if (!space_each_process(images[i], &session, track_game, &scan) || scan.failed)
            return SPACE_SHUTDOWN_FAILED;
    for (size_t i = 0; i < shutdown->count; ++i)
        if (now >= shutdown->clients[i].deadline)
            TerminateProcess(shutdown->clients[i].handle, 0);
    if (scan.found)
        shutdown->quiet_since = now;
    return now - shutdown->quiet_since >= (shutdown->fast ? 450u : 3000u) ?
        SPACE_SHUTDOWN_CLOSED : SPACE_SHUTDOWN_PENDING;
}
