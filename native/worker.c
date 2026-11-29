#include "log_tail.h"
#include "space_json.h"
#include "workspace_input.h"
#include "workspace_protocol.h"
#include "workspace_shutdown.h"

#include <limits.h>
#include <math.h>
#include <process.h>
#include <roapi.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <winhttp.h>

enum {
    STATE_CHANGED = WM_APP + 1,
    WORKER_TIMER_ID = 1,
    WORKER_IDLE_MS = 160,
    WORKER_ACTIVE_MS = 40,
    MONITOR_INTERVAL_MS = 500,
    STATUS_PUBLISH_MS = 1000,
    NETWORK_TIMEOUT_MS = 1800,
    NETWORK_RETRY_PROBE_MS = 1000,
    CAPTURE_TIMEOUT_MS = 8500,
    SETTINGS_LIMIT = 16384,
    START_MODE_LIMIT = 32,
    HEARTBEAT_LIMIT = 128,
    HEARTBEAT_READ_MS = 250,
    HEARTBEAT_START_MS = 5000,
    STATUS_RECORD_CAPACITY = 2048,
    DEFAULT_RECONNECT_DELAY = 2,
    MAX_RECONNECT_DELAY = 180,
};

typedef struct {
    volatile LONG references;
    SpaceGameWindow game;
    SpaceBytes png;
} CaptureJob;

typedef struct {
    SpacePath logs;
    SpacePath settings;
    SpacePath checkpoint;
    SpaceLogTail *tail;
    SpaceReconnect reconnect;
    uint64_t next_poll;
    SpaceTime last_join;
    char scene_place[SPACE_PLACE_CAPACITY];
    SpaceTime saved_due, saved_observed;
    uint64_t scene;
    bool baseline_requested;
    unsigned notice_number;
    char notice_id[SPACE_ID_CAPACITY];
} WorkerMonitor;

typedef struct {
    SpaceTime due, probe_due;
    uint64_t next_probe;
    HANDLE thread;
    SpaceReconnectNetwork result;
} WorkerNetwork;

typedef struct {
    SpaceGameWindow game, confirmed;
    SpacePointer pointer;
    SpaceClick click;
    char last_command[SPACE_CLICK_COMMAND_CAPACITY];
    char acknowledgement[SPACE_CLICK_COMMAND_CAPACITY];
    char confirmation_id[SPACE_ID_CAPACITY];
    char point_loss_id[SPACE_ID_CAPACITY];
    const char *status;
    const char *point_loss;
    SpaceTime heartbeat;
    uint64_t next_heartbeat_read, heartbeat_start_deadline;
    bool desired, heartbeat_lost;
} WorkerInput;

typedef struct {
    SpaceGameWindow game;
    SpaceMessage request;
    HANDLE thread;
    CaptureJob *job;
    uint64_t deadline;
    uint64_t scene;
    bool pending;
} WorkerCapture;

typedef struct {
    uint64_t last_publish;
    char last_record[STATUS_RECORD_CAPACITY];
    char last_request[SPACE_ID_CAPACITY];
    SpaceMessage reply;
    bool replying;
    bool exit_after_reply;
} WorkerChannel;

typedef struct {
    SpacePath shared;
    DWORD session;
    UINT interval;
    WorkerMonitor monitoring;
    WorkerNetwork network;
    WorkerInput input;
    WorkerCapture capture;
    WorkerChannel channel;
    SpaceShutdown *shutdown;
} Worker;

static bool read_shared(const Worker *worker, const wchar_t *name, size_t limit, SpaceBytes *out)
{
    SpacePath path;
    *out = (SpaceBytes){0};
    return space_path_join(&path, worker->shared.text, name) && space_read_state(path.text, limit, out);
}

static bool publish_shared(const Worker *worker, const wchar_t *name, const char *data, size_t size)
{
    SpacePath path;
    return space_path_join(&path, worker->shared.text, name) && space_publish(path.text, data, size);
}

static unsigned __stdcall network_probe(void *unused)
{
    (void)unused;
    HINTERNET transport = WinHttpOpen(L"Roblox Space", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    HINTERNET server = NULL, request = NULL;
    unsigned online = 0;
    if (!transport || !WinHttpSetTimeouts(transport,
        NETWORK_TIMEOUT_MS, NETWORK_TIMEOUT_MS, NETWORK_TIMEOUT_MS, NETWORK_TIMEOUT_MS))
        goto finish;
    server = WinHttpConnect(transport, L"www.roblox.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!server)
        goto finish;
    request = WinHttpOpenRequest(server, L"HEAD", L"/", NULL, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    DWORD status = 0, size = sizeof(status);
    online = request && WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect)) &&
        WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(request, NULL) &&
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX) &&
        status >= HTTP_STATUS_OK && status < HTTP_STATUS_SERVER_ERROR && status != HTTP_STATUS_PROXY_AUTH_REQ;
finish:
    if (request) WinHttpCloseHandle(request);
    if (server) WinHttpCloseHandle(server);
    if (transport) WinHttpCloseHandle(transport);
    return online;
}

static void network_target(WorkerNetwork *network, SpaceTime due)
{
    if (network->due != due) {
        network->due = due;
        network->probe_due = 0;
        network->result = SPACE_NETWORK_CHECKING;
        network->next_probe = 0;
    }
}

static void network_complete(WorkerNetwork *network, bool online, uint64_t now)
{
    if (network->due && network->probe_due == network->due) {
        network->result = online ? SPACE_NETWORK_ONLINE : SPACE_NETWORK_OFFLINE;
        network->next_probe = now + NETWORK_RETRY_PROBE_MS;
    }
}

static SpaceReconnectNetwork poll_network(WorkerNetwork *network, SpaceTime due, uint64_t now)
{
    network_target(network, due);
    if (network->thread) {
        const DWORD wait = WaitForSingleObject(network->thread, 0);
        if (wait != WAIT_TIMEOUT) {
            DWORD exit_code = 0;
            const bool online = wait == WAIT_OBJECT_0 && GetExitCodeThread(network->thread, &exit_code) && exit_code == 1;
            CloseHandle(network->thread);
            network->thread = NULL;
            network_complete(network, online, now);
        }
    }
    if (due && !network->thread && network->result != SPACE_NETWORK_ONLINE && now >= network->next_probe) {
        network->probe_due = due;
        network->next_probe = now + NETWORK_RETRY_PROBE_MS;
        network->thread = (HANDLE)_beginthreadex(NULL, 0, network_probe, NULL, 0, NULL);
    }
    return network->result;
}

static bool clear_checkpoint(WorkerMonitor *monitor)
{
    if (*monitor->checkpoint.text && !DeleteFileW(monitor->checkpoint.text) &&
        GetLastError() != ERROR_FILE_NOT_FOUND)
        return false;
    monitor->saved_due = monitor->saved_observed = 0;
    return true;
}

static void save_checkpoint(WorkerMonitor *monitor)
{
    if (!*monitor->checkpoint.text)
        return;
    const SpaceReconnect *game = &monitor->reconnect;
    if (!game->state.pending || !game->disconnect_open || !game->last_observed) {
        if (monitor->saved_due)
            clear_checkpoint(monitor);
        return;
    }
    if (monitor->saved_due == game->due && monitor->saved_observed == game->last_observed)
        return;
    char due[SPACE_TIMESTAMP_CAPACITY], observed[SPACE_TIMESTAMP_CAPACITY], record[160];
    if (!space_format_utc(game->due, true, due) || !space_format_utc(game->last_observed, true, observed))
        return;
    const int size = snprintf(record, sizeof(record), "due=%s\nobserved=%s\nattempts=%d\nplace=%s",
        due, observed, game->state.attempts, game->state.place);
    if (size > 0 && size < (int)sizeof(record) && space_publish(monitor->checkpoint.text, record, (size_t)size)) {
        monitor->saved_due = game->due;
        monitor->saved_observed = game->last_observed;
    }
}

static void restore_checkpoint(WorkerMonitor *monitor, SpaceTime now)
{
    SpaceBytes record;
    if (!*monitor->checkpoint.text || !space_read_state(monitor->checkpoint.text, 160, &record))
        return;
    SpaceReconnect *game = &monitor->reconnect;
    const SpaceField due = space_field(record.data, "due"), observed = space_field(record.data, "observed");
    const SpaceField place = space_field(record.data, "place");
    SpaceTime due_at, seen_at;
    DWORD attempts = 0;
    char target[SPACE_PLACE_CAPACITY] = {0}, parsed[SPACE_PLACE_CAPACITY];
    if (place.length && place.length < sizeof(target))
        memcpy(target, place.data, place.length);
    if (space_parse_utc(due.data, due.length, &due_at) && due_at && due_at <= now + 180 * SPACE_SECOND &&
        space_parse_utc(observed.data, observed.length, &seen_at) && seen_at && seen_at <= now &&
        space_field_dword(space_field(record.data, "attempts"), &attempts) && attempts <= INT_MAX &&
        (game->fixed_place[0] || (space_place_from_input(target, parsed) && !strcmp(target, parsed)))) {
        memcpy(game->state.place, target, sizeof(target));
        game->state.pending = game->disconnect_open = game->recovering = true;
        game->state.status = SPACE_MONITOR_PENDING;
        game->state.attempts = (int)attempts;
        game->due = monitor->saved_due = due_at;
        game->started = game->last_observed = monitor->saved_observed = seen_at;
    } else {
        clear_checkpoint(monitor);
    }
    space_bytes_free(&record);
}

static bool open_roblox(void *context, const char *place)
{
    WorkerMonitor *monitor = context;
    if (!space_workspace_session())
        return false;
    if (!clear_checkpoint(monitor)) {
        Sleep(25);
        if (!clear_checkpoint(monitor)) {
            Sleep(50);
            if (!clear_checkpoint(monitor))
                return false;
        }
    }
    wchar_t uri[48];
    if (swprintf(uri, sizeof(uri) / sizeof(uri[0]), L"roblox://placeId=%hs", place) < 0)
        return false;
    SHELLEXECUTEINFOW open = { .cbSize = sizeof(open), .fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC,
        .lpFile = uri, .nShow = SW_SHOWNORMAL };
    return ShellExecuteExW(&open);
}

static bool configure(Worker *worker)
{
    WorkerMonitor *monitor = &worker->monitoring;
    SpaceBytes file;
    if (!space_read_state(monitor->settings.text, SETTINGS_LIMIT, &file)) {
        const DWORD error = GetLastError();
        return (error == ERROR_PATH_NOT_FOUND || error == ERROR_FILE_NOT_FOUND) &&
            space_reconnect_configure(&monitor->reconnect, "", DEFAULT_RECONNECT_DELAY);
    }
    if (!file.size) {
        space_bytes_free(&file);
        return space_reconnect_configure(&monitor->reconnect, "", DEFAULT_RECONNECT_DELAY);
    }
    SpaceJson *config = space_json_parse(file.data, file.size);
    space_bytes_free(&file);
    if (!config)
        return false;
    char target[SETTINGS_LIMIT + 1], place[SPACE_PLACE_CAPACITY] = {0};
    double delay = DEFAULT_RECONNECT_DELAY;
    const bool ok = space_json_text(config, L"Target", target, sizeof(target)) &&
        (!*target || space_place_from_input(target, place)) &&
        space_json_number(config, L"Delay", DEFAULT_RECONNECT_DELAY, &delay) && isfinite(delay);
    space_json_free(config);
    return ok && space_reconnect_configure(&monitor->reconnect, place,
        (int)fmin(fmax(delay, 1), MAX_RECONNECT_DELAY));
}

typedef struct { DWORD pid; unsigned count; } Players;

static bool count_players(void *context, DWORD pid)
{
    Players *players = context;
    players->pid = pid;
    return ++players->count < 2;
}

static void invalidate_point(WorkerInput *input, const char *reason)
{
    if (!reason || input->confirmation_id[0]) {
        input->point_loss = reason;
        if (reason)
            memcpy(input->point_loss_id, input->confirmation_id, sizeof(input->point_loss_id));
        else
            input->point_loss_id[0] = '\0';
    }
    input->confirmed = (SpaceGameWindow){0};
    input->confirmation_id[0] = '\0';
    input->desired = input->heartbeat_lost = false;
}

static void check_click_target(WorkerInput* input)
{
    if (space_game_valid(&input->confirmed) && space_game_valid(&input->game) &&
        input->confirmed.size.cx == input->game.size.cx &&
        input->confirmed.size.cy == input->game.size.cy)
        input->confirmed = input->game;
}

static bool click_target_paused(const WorkerInput *input)
{
    return space_game_valid(&input->confirmed) && !space_same_game(&input->confirmed, &input->game);
}

static void observe_scene(Worker *worker, const SpaceLogRead *events)
{
    WorkerMonitor *monitor = &worker->monitoring;
    for (size_t i = 0; i < events->count; ++i) {
        const SpaceLogEvent *event = &events->events[i];
        if (event->signal != SPACE_SIGNAL_JOINING ||
            (event->at ? event->at <= monitor->last_join : events->baseline))
            continue;
        if (event->at)
            monitor->last_join = event->at;
        const bool known_place = monitor->scene_place[0] != '\0';
        const bool same_place = known_place && !strcmp(monitor->scene_place, event->place);
        memcpy(monitor->scene_place, event->place, sizeof(monitor->scene_place));
        if (events->baseline && (!known_place || same_place))
            continue;
        ++monitor->scene;
        if (!same_place)
            invalidate_point(&worker->input, "place-changed");
    }
}

static void poll_monitor(Worker *worker, SpaceTime now, uint64_t steady)
{
    Players players = {0};
    if (!space_each_process(L"RobloxPlayerBeta.exe", &worker->session, count_players, &players)) {
        worker->input.game = (SpaceGameWindow){0};
        return;
    }
    const SpaceTime started = players.count == 1 ? space_process_start(players.pid) : 0;
    worker->input.game = started ? space_game_window(players.pid, started) : (SpaceGameWindow){0};
    SpacePath log;
    if ((started || !players.count) && space_latest_player_log(worker->monitoring.logs.text, started, &log)) {
        SpaceLogRead events;
        if (space_log_tail_read(worker->monitoring.tail, log.text, worker->monitoring.baseline_requested, &events)) {
            worker->monitoring.baseline_requested = false;
            observe_scene(worker, &events);
            if (events.baseline)
                space_reconnect_snapshot(&worker->monitoring.reconnect, events.events, events.count, now, started != 0);
            else
                for (size_t i = 0; i < events.count; ++i)
                    space_reconnect_apply(&worker->monitoring.reconnect, &events.events[i], now);
            space_log_read_free(&events);
        }
    }
    if (!players.count)
        space_reconnect_process_closed(&worker->monitoring.reconnect);
    SpaceReconnect *monitor = &worker->monitoring.reconnect;
    const SpaceTime probe_due = players.count < 2 && monitor->state.pending && now >= monitor->due ? monitor->due : 0;
    const SpaceReconnectNetwork network = poll_network(&worker->network, probe_due, steady);
    if (players.count < 2)
        space_reconnect_tick(monitor, now, network, open_roblox, &worker->monitoring);
}

static void release_capture(CaptureJob *job)
{
    if (InterlockedDecrement(&job->references) == 0) {
        space_bytes_free(&job->png);
        free(job);
    }
}

static unsigned __stdcall capture_frame(void *context)
{
    CaptureJob *job = context;
    if (SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED))) {
        space_capture_png(&job->game, &job->png);
        CoUninitialize();
    }
    release_capture(job);
    return 0;
}

static bool begin_capture(Worker *worker, const SpaceMessage *request, uint64_t now)
{
    if (!space_game_valid(&worker->input.game) || worker->capture.job || worker->input.click.down)
        return false;
    CaptureJob *job = calloc(1, sizeof(*job));
    if (!job)
        return false;
    job->references = 2;
    job->game = worker->input.game;
    HANDLE thread = (HANDLE)_beginthreadex(NULL, 0, capture_frame, job, 0, NULL);
    if (!thread) {
        free(job);
        return false;
    }
    worker->capture.job = job;
    worker->capture.thread = thread;
    worker->capture.request = *request;
    worker->capture.deadline = now + CAPTURE_TIMEOUT_MS;
    worker->capture.scene = worker->monitoring.scene;
    worker->capture.pending = true;
    return true;
}

static void poll_capture(Worker *worker, uint64_t now)
{
    if (!worker->capture.job)
        return;
    if (WaitForSingleObject(worker->capture.thread, 0) == WAIT_OBJECT_0) {
        CaptureJob *job = worker->capture.job;
        if (worker->capture.pending && worker->capture.scene == worker->monitoring.scene &&
            space_same_game(&job->game, &worker->input.game) && job->png.size) {
            SpacePath frame;
            if (space_frame_path(worker->shared.text, worker->capture.request.id, &frame) &&
                space_publish(frame.text, job->png.data, job->png.size)) {
                worker->capture.game = job->game;
                worker->capture.request.width = job->game.size.cx;
                worker->capture.request.height = job->game.size.cy;
                worker->capture.request.ok = true;
            }
        }
        CloseHandle(worker->capture.thread);
        worker->capture.thread = NULL;
        worker->capture.job = NULL;
        release_capture(job);
    } else if (!worker->capture.pending || now < worker->capture.deadline) {
        return;
    }
    if (worker->capture.pending) {
        if (!worker->capture.request.ok)
            strcpy_s(worker->capture.request.error, sizeof(worker->capture.request.error),
                "无法读取截图。请让 Roblox 游戏在空间内完整显示后重试。");
        worker->channel.reply = worker->capture.request;
        worker->channel.replying = true;
        worker->capture.pending = false;
    }
}

typedef struct {
    SpaceMessage message;
    SpaceTime time;
    uint64_t steady;
} WorkerRequest;

typedef const char *(*RequestHandler)(Worker *worker, WorkerRequest *request);

/* NULL defers the response to the capture thread. An empty string means no error. */
static const char *request_capture(Worker *worker, WorkerRequest *request)
{
    worker->capture.game = (SpaceGameWindow){0};
    invalidate_point(&worker->input, NULL);
    worker->input.game = space_current_game(worker->session);
    return begin_capture(worker, &request->message, request->steady) ? NULL :
        "请还原空间内的 Roblox 游戏窗口，等上次截图结束后重试。";
}

static const char *request_point(Worker *worker, WorkerRequest *request)
{
    WorkerInput *input = &worker->input;
    const SpaceMessage *message = &request->message;
    input->game = space_current_game(worker->session);
    const POINT point = {message->x, message->y};
    const bool confirmed = !input->click.down && worker->capture.scene == worker->monitoring.scene &&
        space_same_game(&worker->capture.game, &input->game) &&
        space_allows_point((SIZE){message->width, message->height}, input->game.size, point);
    worker->capture.game = (SpaceGameWindow){0};
    if (!confirmed)
        return "游戏窗口或画面大小已变化，请重新截图选点。";
    input->confirmed = input->game;
    input->point_loss = NULL;
    input->point_loss_id[0] = '\0';
    memcpy(input->confirmation_id, message->id, sizeof(message->id));
    input->pointer.point = point;
    request->message.ok = true;
    return "";
}

static const char* request_restore_point(Worker* worker, WorkerRequest* request)
{
    WorkerInput* input = &worker->input;
    const SpaceMessage* message = &request->message;
    input->game = space_current_game(worker->session);
    const POINT point = { message->x, message->y };
    if (input->click.down || !space_game_valid(&input->game) ||
        !space_allows_point((SIZE) { message->width, message->height }, input->game.size, point))
        return "保存的 point 和现在的游戏windows not match.";
    input->confirmed = input->game;
    input->point_loss = NULL;
    input->point_loss_id[0] = '\0';
    memcpy(input->confirmation_id, message->id, sizeof(message->id));
    input->pointer.point = point;
    request->message.ok = true;
    return "";
}

static const char* request_monitor(Worker* worker, WorkerRequest* request)
{
    if (!configure(worker))
        return "无法读取工作区中的游戏设置。";
    SpaceReconnect *monitor = &worker->monitoring.reconnect;
    if (!strcmp(request->message.action, "manual-reconnect"))
        space_reconnect_manual(monitor, request->time);
    else if (!monitor->state.enabled) {
        space_reconnect_start(monitor, request->time);
        worker->monitoring.baseline_requested = true;
        worker->monitoring.next_poll = 0;
    }
    request->message.ok = true;
    return "";
}

static const char *request_monitor_off(Worker *worker, WorkerRequest *request)
{
    space_reconnect_stop(&worker->monitoring.reconnect);
    request->message.ok = true;
    return "";
}

static const char *request_input_state(Worker *worker, WorkerRequest *request)
{
    request->message.ok = true;
    request->message.width = worker->input.game.size.cx;
    request->message.height = worker->input.game.size.cy;
    return "";
}

static const char *request_maximize(Worker *worker, WorkerRequest *request)
{
    worker->input.game = space_current_game(worker->session);
    if (!space_game_valid(&worker->input.game))
        return "请先在空间里打开 Roblox。";
    ShowWindowAsync(worker->input.game.window, SW_MAXIMIZE);
    SetForegroundWindow(worker->input.game.window);
    request->message.ok = true;
    return "";
}

static const char *request_shutdown(Worker *worker, WorkerRequest *request)
{
    space_reconnect_stop(&worker->monitoring.reconnect);
    const bool fast = !strcmp(request->message.action, "shutdown-fast");
    worker->shutdown = space_shutdown_create(worker->session, fast, request->steady);
    return worker->shutdown ? "" : "无法初始化游戏退出。";
}

typedef struct {
    const char *name;
    RequestHandler handle;
    bool keep_clicking;
} RequestAction;

static const RequestAction actions[] = {
    {"capture", request_capture, false},
    {"point", request_point, false},
    {"restore-point", request_restore_point, false},
    {"monitor-on", request_monitor, false},
    {"manual-reconnect", request_monitor, false},
    {"monitor-off", request_monitor_off, false},
    {"input-state", request_input_state, true},
    {"maximize-game", request_maximize, false},
    {"shutdown", request_shutdown, false},
    {"shutdown-fast", request_shutdown, false},
};

static void dispatch_request(Worker *worker, WorkerRequest *request)
{
    SpaceMessage *message = &request->message;
    message->ok = false;
    message->error[0] = '\0';
    const RequestAction *action = NULL;
    for (size_t i = 0; i < sizeof(actions) / sizeof(actions[0]); ++i) {
        if (!strcmp(message->action, actions[i].name)) {
            action = &actions[i];
            break;
        }
    }
    if (!action || !action->keep_clicking) {
        worker->input.desired = false;
        worker->input.heartbeat_lost = false;
        const SpacePointerBackend pointer = space_pointer_backend(&worker->input.pointer);
        space_click_stop(&worker->input.click, &pointer);
    }
    const char *error = action ? action->handle(worker, request) : "不支持的空间指令。";
    if (error) {
        strcpy_s(message->error, sizeof(message->error), error);
        worker->channel.reply = *message;
        worker->channel.replying = true;
    }
}

static void process_request(Worker *worker, SpaceTime time, uint64_t now)
{
    SpaceBytes bytes;
    if (!read_shared(worker, L"space-ui-command", SPACE_MESSAGE_LIMIT, &bytes))
        return;
    WorkerRequest request = {.time = time, .steady = now};
    const bool valid = space_message_read(bytes.data, bytes.size, &request.message);
    space_bytes_free(&bytes);
    if (!valid || !strcmp(request.message.id, worker->channel.last_request))
        return;
    memcpy(worker->channel.last_request, request.message.id, sizeof(request.message.id));
    dispatch_request(worker, &request);
}


static bool heartbeat_fresh(SpaceTime time, SpaceTime now)
{
    return time &&
        (time < now ? now - time <= 20 * SPACE_SECOND : time - now <= 5 * SPACE_SECOND);
}

static bool confirm_input_heartbeat(WorkerInput* input, SpaceTime received, SpaceTime now, uint64_t steady)
{
    if (!input->desired)
        return false;
    const bool previous_fresh = heartbeat_fresh(input->heartbeat, now);
    if (heartbeat_fresh(received, now) && (!previous_fresh || received >= input->heartbeat))
        input->heartbeat = received;
    if (heartbeat_fresh(input->heartbeat, now)) {
        input->heartbeat_lost = false;
        return true;
    }
    if (input->heartbeat || steady >= input->heartbeat_start_deadline)
        input->heartbeat_lost = true;
    return false;
}

static void pump_click(Worker *worker, SpaceTime now, uint64_t steady)
{
    WorkerInput *input = &worker->input;
    SpaceTime received = 0;
    if (input->desired && steady >= input->next_heartbeat_read) {
        SpaceBytes bytes;
        if (read_shared(worker, L"host-heartbeat", HEARTBEAT_LIMIT, &bytes)) {
            if (!space_parse_utc(bytes.data, bytes.size, &received))
                received = 0;
            space_bytes_free(&bytes);
        }
        input->next_heartbeat_read = steady + HEARTBEAT_READ_MS;
    }
    const bool heartbeat = confirm_input_heartbeat(input, received, now, steady);
    const bool confirmed = space_game_valid(&input->confirmed);
    const bool paused = click_target_paused(input);
    const SpaceMonitorState* mon = &worker->monitoring.reconnect.state;
    const bool reconnecting = mon->enabled && (mon->pending || mon->in_flight ||
        mon->status == SPACE_MONITOR_DISCONNECTED || mon->status == SPACE_MONITOR_OFFLINE ||
        mon->status == SPACE_MONITOR_TIMED_OUT || mon->status == SPACE_MONITOR_BLOCKED ||
        mon->status == SPACE_MONITOR_MISSING_PLACE || mon->status == SPACE_MONITOR_LAUNCH_FAILED);
    const bool connected = !reconnecting;
    const bool allowed = input->desired && heartbeat && !worker->shutdown && !worker->capture.pending &&
        confirmed && !paused && connected;
    worker->input.pointer.game = worker->input.game;
    const SpacePointerBackend pointer = space_pointer_backend(&worker->input.pointer);
    const SpaceClickEvent event = space_click_tick(&worker->input.click, steady, allowed, &pointer);
    if (!confirmed) worker->input.status = "点击：位置待设置";
    else if (input->heartbeat_lost) worker->input.status = "点击：主窗口心跳超时，按 F6 重新开启";
    else if (paused) worker->input.status = "点击：已保留选点，等待游戏窗口恢复";
    else if (!worker->input.desired) worker->input.status = "点击：已关闭";
    else if (!heartbeat) worker->input.status = "点击：正在确认主窗口状态";
    else if (!connected) worker->input.status = "点击：等待监测确认游戏已连接";
    else if (event == SPACE_CLICK_SENT) worker->input.status = "点击：独立工作区内已发送 · 每秒一次";
    else if (event == SPACE_CLICK_UNAVAILABLE) worker->input.status = "点击：游戏窗口或鼠标位置暂不可用";
    if (!worker->input.click.down || worker->input.desired)
        memcpy(worker->input.acknowledgement, worker->input.last_command, sizeof(worker->input.last_command));
}

static const char *boolean_text(bool value)
{
    return value ? "True" : "False";
}

static void publish_status(Worker *worker, SpaceTime now, uint64_t steady)
{
    const SpaceMonitorState *state = &worker->monitoring.reconnect.state;
    if (state->disconnect_number != worker->monitoring.notice_number && space_new_id(worker->monitoring.notice_id))
        worker->monitoring.notice_number = state->disconnect_number;
    char at[SPACE_TIMESTAMP_CAPACITY], disconnected[SPACE_TIMESTAMP_CAPACITY] = {0}, record[STATUS_RECORD_CAPACITY];
    if (!space_format_utc(now, false, at))
        return;
    if (state->disconnect_at)
        space_format_utc(state->disconnect_at, false, disconnected);
    const int length = snprintf(record, sizeof(record),
        "session=%lu\npid=%lu\nmonitoring=%s\nconnected=%s\nplace=%s\ndisconnectId=%s\n"
        "disconnectCode=%d\ndisconnectAt=%s\nreconnectDelay=%d\nreconnectAttempts=%d\n"
        "logPollMs=%d\nui=2\nnotifications=1\n"
        "input=native-absolute\nclicking=%s\nclickHeartbeatLost=%s\npointConfirmed=%s\npointPaused=%s\npointLoss=%s\npointLossId=%s\n"
        "command=%s\npointConfirmationId=%s\n"
        "x=%ld\ny=%ld\nconfirmedWidth=%ld\nconfirmedHeight=%ld\nstatus=%s\nmonitorStatus=%s",
        worker->session, GetCurrentProcessId(), boolean_text(state->enabled), boolean_text(state->connected),
        state->place, worker->monitoring.notice_id, state->disconnect_code, disconnected,
        worker->monitoring.reconnect.delay_seconds, state->attempts,
        MONITOR_INTERVAL_MS,
        boolean_text(worker->input.desired || worker->input.click.down), boolean_text(worker->input.heartbeat_lost),
        boolean_text(space_game_valid(&worker->input.confirmed)),
        boolean_text(click_target_paused(&worker->input)), worker->input.point_loss ? worker->input.point_loss : "",
        worker->input.point_loss_id,
        worker->input.acknowledgement, worker->input.confirmation_id, worker->input.pointer.point.x, worker->input.pointer.point.y,
        worker->input.confirmed.size.cx, worker->input.confirmed.size.cy, worker->input.status ? worker->input.status : "",
        space_monitor_status_code(state->status));
    if (length < 0 || length >= (int)sizeof(record) ||
        (steady - worker->channel.last_publish < STATUS_PUBLISH_MS && !strcmp(record, worker->channel.last_record)))
        return;
    char output[sizeof(record) + SPACE_TIMESTAMP_CAPACITY + 4];
    const int size = snprintf(output, sizeof(output), "at=%s\n%s", at, record);
    if (size > 0 && size < (int)sizeof(output) && publish_shared(worker, L"worker-status", output, (size_t)size)) {
        memcpy(worker->channel.last_record, record, (size_t)length + 1);
        worker->channel.last_publish = steady;
    }
}

static bool poll_worker(Worker *worker, HWND window)
{
    if (!space_workspace_session())
        return false;
    const SpaceTime now = space_utc_now();
    const uint64_t steady = GetTickCount64();
    if (!worker->shutdown && !worker->channel.exit_after_reply && steady >= worker->monitoring.next_poll) {
        poll_monitor(worker, now, steady);
        worker->monitoring.next_poll = steady + MONITOR_INTERVAL_MS;
    }
    SpaceBytes command;
    if (read_shared(worker, L"host-command", SPACE_CLICK_COMMAND_CAPACITY - 1, &command)) {
        bool enabled;
        if (strcmp(command.data, worker->input.last_command) && space_parse_click(command.data, &enabled)) {
            memcpy(worker->input.last_command, command.data, command.size + 1);
            worker->input.heartbeat_lost = false;
            worker->input.heartbeat = 0;
            worker->input.next_heartbeat_read = 0;
            worker->input.heartbeat_start_deadline = steady + HEARTBEAT_START_MS;
            worker->input.desired = enabled && !worker->shutdown && !worker->channel.exit_after_reply &&
                !worker->capture.pending && space_game_valid(&worker->input.confirmed) && !worker->input.click.down;
        }
        space_bytes_free(&command);
    }
    poll_capture(worker, steady);
    if (worker->shutdown) {
        const SpaceShutdownResult status = space_shutdown_poll(worker->shutdown, steady);
        if (status != SPACE_SHUTDOWN_PENDING) {
            worker->channel.exit_after_reply = worker->channel.reply.ok = status == SPACE_SHUTDOWN_CLOSED;
            if (!worker->channel.reply.ok)
                strcpy_s(worker->channel.reply.error, sizeof(worker->channel.reply.error), "空间内 Roblox 未能退出，请稍后重试。");
            space_shutdown_free(worker->shutdown);
            worker->shutdown = NULL;
        }
    } else if (!worker->channel.replying && !worker->capture.pending) {
        process_request(worker, now, steady);
    }
    check_click_target(&worker->input);
    save_checkpoint(&worker->monitoring);
    pump_click(worker, now, steady);
    publish_status(worker, now, steady);
    if (worker->channel.replying && !worker->shutdown && !worker->input.click.down) {
        SpaceBytes reply;
        if (space_message_write(&worker->channel.reply, &reply)) {
            const bool written = publish_shared(worker, L"space-ui-reply", reply.data, reply.size);
            space_bytes_free(&reply);
            if (written) {
                worker->channel.replying = false;
                if (worker->channel.exit_after_reply)
                    return false;
            }
        }
    }
    const UINT interval = worker->input.desired || worker->shutdown || worker->capture.pending || worker->input.click.down ?
        WORKER_ACTIVE_MS : WORKER_IDLE_MS;
    if (interval != worker->interval) {
        if (!SetTimer(window, WORKER_TIMER_ID, interval, NULL))
            return false;
        worker->interval = interval;
    }
    return true;
}

static LRESULT CALLBACK worker_window(HWND window, UINT message, WPARAM w, LPARAM l)
{
    if (message == WM_NCCREATE) {
        const CREATESTRUCTW *create = (const CREATESTRUCTW *)l;
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)create->lpCreateParams);
    } else if ((message == WM_TIMER && w == WORKER_TIMER_ID) || message == STATE_CHANGED) {
        Worker *worker = (Worker *)GetWindowLongPtrW(window, GWLP_USERDATA);
        if (worker && !poll_worker(worker, window))
            DestroyWindow(window);
        return 0;
    } else if (message == WM_DESTROY) {
        KillTimer(window, WORKER_TIMER_ID);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, w, l);
}

static bool initialize_worker(Worker *worker)
{
    SpacePath local;
    if (!space_known_folder(&worker->shared, &FOLDERID_ProgramData) ||
        !space_path_join(&worker->shared, worker->shared.text, L"RobloxSpace") ||
        !space_known_folder(&local, &FOLDERID_LocalAppData) ||
        !space_path_join(&worker->monitoring.logs, local.text, L"Roblox\\logs") ||
        !space_path_join(&worker->monitoring.settings, local.text, L"RobloxSpaceWorker\\settings.json") ||
        !ProcessIdToSessionId(GetCurrentProcessId(), &worker->session))
        return false;
    worker->monitoring.tail = space_log_tail_create();
    if (!worker->monitoring.tail)
        return false;
    space_reconnect_init(&worker->monitoring.reconnect);
    SpaceBytes previous;
    if (read_shared(worker, L"space-ui-command", SPACE_MESSAGE_LIMIT, &previous)) {
        SpaceMessage message;
        if (space_message_read(previous.data, previous.size, &message))
            memcpy(worker->channel.last_request, message.id, sizeof(message.id));
        space_bytes_free(&previous);
    }
    if (read_shared(worker, L"host-command", SPACE_CLICK_COMMAND_CAPACITY - 1, &previous)) {
        memcpy(worker->input.last_command, previous.data, previous.size + 1);
        space_bytes_free(&previous);
    }
    bool paused = false;
    if (read_shared(worker, L"worker-start-mode", START_MODE_LIMIT, &previous)) {
        paused = !strcmp(previous.data, "paused");
        space_bytes_free(&previous);
    }
    if (read_shared(worker, L"worker-recovery-scope", SPACE_ID_CAPACITY - 1, &previous)) {
        if (space_valid_id(previous.data)) {
            wchar_t name[80];
            if (swprintf(name, sizeof(name) / sizeof(name[0]), L"worker-reconnect-%hs", previous.data) > 0)
                space_path_join(&worker->monitoring.checkpoint, worker->shared.text, name);
        }
        space_bytes_free(&previous);
    }
    if (configure(worker) && !paused) {
        const SpaceTime now = space_utc_now();
        space_reconnect_start(&worker->monitoring.reconnect, now);
        restore_checkpoint(&worker->monitoring, now);
    } else {
        clear_checkpoint(&worker->monitoring);
    }
    return true;
}

static int worker_events(HINSTANCE instance, Worker *worker)
{
    const WNDCLASSW type = { .lpfnWndProc = worker_window, .hInstance = instance,
        .lpszClassName = L"RobloxSpaceNativeWorker" };
    if (!RegisterClassW(&type))
        return (int)GetLastError();
    HWND window = CreateWindowExW(0, type.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, NULL, NULL, instance, worker);
    if (!window)
        return (int)GetLastError();
    if (!SetTimer(window, WORKER_TIMER_ID, WORKER_IDLE_MS, NULL)) {
        const int error = (int)GetLastError();
        DestroyWindow(window);
        return error;
    }
    worker->interval = WORKER_IDLE_MS;
    HANDLE signal = FindFirstChangeNotificationW(worker->shared.text, FALSE,
        FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE);
    SendMessageW(window, STATE_CHANGED, 0, 0);
    int result = 0;
    bool running = true;
    while (running) {
        const DWORD watched = signal == INVALID_HANDLE_VALUE ? 0 : 1;
        const DWORD wake = MsgWaitForMultipleObjectsEx(watched, &signal, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (wake == WAIT_FAILED) {
            result = (int)GetLastError();
            break;
        }
        if (watched && wake == WAIT_OBJECT_0) {
            if (!FindNextChangeNotification(signal)) {
                FindCloseChangeNotification(signal);
                signal = INVALID_HANDLE_VALUE;
            }
            if (IsWindow(window))
                SendMessageW(window, STATE_CHANGED, 0, 0);
        }
        MSG message;
        while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) {
                result = (int)message.wParam;
                running = false;
                break;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (signal != INVALID_HANDLE_VALUE) FindCloseChangeNotification(signal);
    if (IsWindow(window)) DestroyWindow(window);
    return result;
}

static bool recovery_self_test(void)
{
    WorkerMonitor *monitor = calloc(1, sizeof(*monitor));
    if (!monitor)
        return false;
    wchar_t temp[MAX_PATH], file[MAX_PATH];
    const DWORD length = GetTempPathW(MAX_PATH, temp);
    bool ok = length && length < MAX_PATH && GetTempFileNameW(temp, L"rbr", 0, file);
    if (ok) {
        const SpaceTime at = 1341000000 * UINT64_C(100000000);
        const SpaceLogEvent loss = {.signal = SPACE_SIGNAL_RETRYABLE, .place = "123", .at = at};
        space_reconnect_init(&monitor->reconnect);
        space_reconnect_start(&monitor->reconnect, at - SPACE_SECOND);
        monitor->reconnect.state.attempts = 35;
        space_reconnect_apply(&monitor->reconnect, &loss, at);
        const SpaceTime due = monitor->reconnect.due;
        ok = space_path_join(&monitor->checkpoint, file, L"");
        if (ok) {
            save_checkpoint(monitor);
            space_reconnect_init(&monitor->reconnect);
            space_reconnect_start(&monitor->reconnect, at + 20 * SPACE_SECOND);
            restore_checkpoint(monitor, at + 20 * SPACE_SECOND);
            ok = monitor->reconnect.state.pending && monitor->reconnect.due == due &&
                monitor->reconnect.last_observed == at && monitor->reconnect.state.attempts == 35 &&
                !monitor->reconnect.state.disconnect_number &&
                !strcmp(monitor->reconnect.state.place, "123") && clear_checkpoint(monitor);
        }
        DeleteFileW(file);
    }
    free(monitor);
    return ok;
}

static bool heartbeat_self_test(void)
{
    const SpaceTime at = 100 * SPACE_SECOND;
    WorkerInput input = { .desired = true, .heartbeat_start_deadline = HEARTBEAT_START_MS };
    if (confirm_input_heartbeat(&input, 0, at, 0) || !input.desired ||
        !confirm_input_heartbeat(&input, at, at, 250) ||
        !confirm_input_heartbeat(&input, 0, at + SPACE_SECOND, 1250) ||
        !confirm_input_heartbeat(&input, 0, at + 20 * SPACE_SECOND, 20250))
        return false;
    if (confirm_input_heartbeat(&input, at, at + 20 * SPACE_SECOND + 1, 20300) ||
        !input.desired || !input.heartbeat_lost ||
        !confirm_input_heartbeat(&input, at + 21 * SPACE_SECOND, at + 21 * SPACE_SECOND, 21000) ||
        input.heartbeat_lost)
        return false;
    input = (WorkerInput){ .desired = true, .heartbeat_start_deadline = HEARTBEAT_START_MS };
    return !confirm_input_heartbeat(&input, 0, at, HEARTBEAT_START_MS - 1) && input.desired &&
        !confirm_input_heartbeat(&input, 0, at + 5 * SPACE_SECOND, HEARTBEAT_START_MS) &&
        input.desired && input.heartbeat_lost;
}

static bool click_window_self_test(void)
{
    const SpaceGameWindow game = {
        .window = (HWND)(uintptr_t)1, .pid = 123, .started = SPACE_SECOND, .size = {1280, 720}
    };
    WorkerInput input = { .confirmed = game, .confirmation_id = "confirmed", .desired = true };
    check_click_target(&input);
    if (!input.desired || !input.confirmation_id[0] || !click_target_paused(&input))
        return false;
    input.game = game;
    input.game.size.cx = 1024;
    check_click_target(&input);
    if (!input.desired || !input.confirmation_id[0] || !click_target_paused(&input))
        return false;
    input.game = game;
    input.game.window = (HWND)(uintptr_t)2;
    check_click_target(&input);
    if (!input.desired || !input.confirmation_id[0] || click_target_paused(&input))
        return false;
    input.game = game;
    input.game.pid = 456;
    input.game.started += SPACE_SECOND;
    check_click_target(&input);
    return input.desired && input.confirmation_id[0] && !click_target_paused(&input) &&
        input.confirmed.pid == 456 && !input.point_loss;
}

static bool worker_dispatch_self_test(void)
{
    Worker *worker = calloc(1, sizeof(*worker));
    if (!worker)
        return false;
    worker->input.desired = true;
    worker->input.game.size = (SIZE){1280, 720};
    strcpy_s(worker->input.confirmation_id, sizeof(worker->input.confirmation_id),
        "ffffffff-ffff-ffff-ffff-ffffffffffff");
    SpaceLogEvent joined = {.signal = SPACE_SIGNAL_JOINING, .place = "123", .at = SPACE_SECOND};
    const SpaceLogRead baseline = {.baseline = true, .events = &joined, .count = 1};
    observe_scene(worker, &baseline);
    const bool kept_point = worker->input.desired && worker->input.confirmation_id[0] &&
        worker->monitoring.last_join == SPACE_SECOND && !worker->monitoring.scene;
    joined.at += SPACE_SECOND;
    const SpaceLogRead appended = {.events = &joined, .count = 1};
    observe_scene(worker, &appended);
    const bool rejoined_same_place = worker->input.desired && worker->input.confirmation_id[0] &&
        worker->monitoring.scene == 1;
    joined.at += SPACE_SECOND;
    strcpy_s(joined.place, sizeof(joined.place), "456");
    observe_scene(worker, &appended);
    const bool invalidated = !worker->input.desired && !worker->input.confirmation_id[0] &&
        worker->monitoring.scene == 2 && worker->input.point_loss && !strcmp(worker->input.point_loss, "place-changed") &&
        !strcmp(worker->input.point_loss_id, "ffffffff-ffff-ffff-ffff-ffffffffffff");
    worker->input.desired = true;
    space_reconnect_init(&worker->monitoring.reconnect);
    space_reconnect_start(&worker->monitoring.reconnect, SPACE_SECOND);
    WorkerRequest request = {.message = {.action = "input-state"}};
    dispatch_request(worker, &request);
    const bool queried = worker->input.desired && worker->channel.replying && worker->channel.reply.ok &&
        worker->channel.reply.width == 1280 && worker->channel.reply.height == 720;

    worker->channel.replying = false;
    strcpy_s(request.message.action, sizeof(request.message.action), "monitor-off");
    dispatch_request(worker, &request);
    const bool stopped = worker->channel.replying && worker->channel.reply.ok &&
        !worker->input.desired && !worker->monitoring.reconnect.state.enabled;

    worker->input.desired = true;
    worker->channel.replying = false;
    strcpy_s(request.message.action, sizeof(request.message.action), "unknown");
    dispatch_request(worker, &request);
    const bool rejected = worker->channel.replying && !worker->channel.reply.ok &&
        worker->channel.reply.error[0] && !worker->input.desired;
    free(worker);
    WorkerNetwork network = {0};
    network_target(&network, SPACE_SECOND);
    network.probe_due = SPACE_SECOND;
    network_complete(&network, true, 100);
    const bool online = network.result == SPACE_NETWORK_ONLINE;
    network_target(&network, 2 * SPACE_SECOND);
    network_complete(&network, true, 200);
    const bool fresh = network.result == SPACE_NETWORK_CHECKING;
    network.probe_due = 2 * SPACE_SECOND;
    network_complete(&network, false, 300);
    const bool offline = network.result == SPACE_NETWORK_OFFLINE && network.next_probe == 300 + NETWORK_RETRY_PROBE_MS;
    network_target(&network, 0);
    return kept_point && rejoined_same_place && invalidated && queried && stopped && rejected && online && fresh && offline &&
        network.result == SPACE_NETWORK_CHECKING &&
        click_window_self_test() && heartbeat_self_test() && recovery_self_test();
}

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE previous, _In_ PWSTR arguments, _In_ int show)
{
    (void)previous;
    (void)show;
    if (!wcscmp(arguments, L"--self-test"))
        return worker_dispatch_self_test() ? 0 : ERROR_GEN_FAILURE;
    if (wcscmp(arguments, L"--start-monitor"))
        return ERROR_INVALID_PARAMETER;
    if (!space_workspace_session())
        return ERROR_ACCESS_DENIED;
    SpacePath path, expected;
    if (!space_module_path(&path) || !space_known_folder(&expected, &FOLDERID_ProgramData) ||
        !space_path_join(&expected, expected.text, L"RobloxSpace\\RobloxSpaceWorker.exe") ||
        !space_wide_equal(path.text, expected.text))
        return ERROR_ACCESS_DENIED;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HANDLE mutex = CreateMutexW(NULL, FALSE, L"Local\\RobloxReconnectHelper_1");
    if (!mutex)
        return (int)GetLastError();
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        return ERROR_ALREADY_EXISTS;
    }
    if (FAILED(RoInitialize(RO_INIT_SINGLETHREADED))) {
        CloseHandle(mutex);
        return ERROR_GEN_FAILURE;
    }
    Worker *worker = calloc(1, sizeof(*worker));
    int result = ERROR_OUTOFMEMORY;
    if (worker) {
        result = initialize_worker(worker) ? worker_events(instance, worker) : ERROR_GEN_FAILURE;
        const SpacePointerBackend pointer = space_pointer_backend(&worker->input.pointer);
        space_click_stop(&worker->input.click, &pointer);
        space_log_tail_free(worker->monitoring.tail);
        space_shutdown_free(worker->shutdown);
        if (worker->network.thread) CloseHandle(worker->network.thread);
        if (worker->capture.thread) CloseHandle(worker->capture.thread);
        if (worker->capture.job) release_capture(worker->capture.job);
        free(worker);
    }
    RoUninitialize();
    CloseHandle(mutex);
    return result;
}
