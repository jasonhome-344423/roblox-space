#include "workspace_input.h"
#include "host_channel.h"
#include "workspace_protocol.h"
#include "workspace_shutdown.h"

#include <roapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned checks;

static void require(bool condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "%s\n", message);
        exit(EXIT_FAILURE);
    }
    ++checks;
}

static void test_messages(void)
{
    require(SUCCEEDED(RoInitialize(RO_INIT_MULTITHREADED)), "initialize Windows Runtime");
    SpaceMessage message = { .action = "capture", .error = "测试 \"\\", .width = 1280, .height = 720,
        .x = -1, .ok = true, .worker_pid = 4520 };
    require(space_new_id(message.id), "generate a request ID");
    SpaceBytes bytes;
    require(space_message_write(&message, &bytes), "write native workspace JSON");
    SpaceMessage received;
    require(space_message_read(bytes.data, bytes.size, &received) && !strcmp(received.id, message.id) &&
        !strcmp(received.action, message.action) && !strcmp(received.error, message.error) &&
        received.ok && received.width == 1280 && received.height == 720 && received.x == -1 &&
        received.worker_pid == 4520, "read the same workspace message and Unicode text");
    space_bytes_free(&bytes);
    char json[512];
    int size = snprintf(json, sizeof(json), "{\"Id\":\"%s\",\"Action\":\"capture\"}", message.id);
    require(size > 0 && space_message_read(json, (size_t)size, &received) &&
        received.width == 0 && received.worker_pid == 0 && !received.ok, "accept absent optional fields");
    size = snprintf(json, sizeof(json), "{\"Id\":\"%s\",\"X\":1.5}", message.id);
    require(size > 0 && !space_message_read(json, (size_t)size, &received), "reject fractional coordinates");
    size = snprintf(json, sizeof(json), "{\"Id\":\"%s\",\"WorkerPid\":4294967296}", message.id);
    require(size > 0 && !space_message_read(json, (size_t)size, &received), "reject overflowing worker PID");
    size = snprintf(json, sizeof(json), "{\"Id\":\"%s\",\"Error\":\"bad\\u0000text\"}", message.id);
    require(size > 0 && !space_message_read(json, (size_t)size, &received), "reject embedded NUL");
    require(!space_valid_id("00000000-0000-0000-0000-000000000000"), "reject nil IDs");
    char command[SPACE_CLICK_COMMAND_CAPACITY];
    snprintf(command, sizeof(command), "on|%s", message.id);
    bool enabled = false;
    require(space_parse_click(command, &enabled) && enabled && !space_parse_click("on|old", &enabled),
        "validate click commands");
    SpacePath screenshot;
    require(space_frame_path(L"C:\\space", message.id, &screenshot) &&
        !wcsncmp(screenshot.text, L"C:\\space\\space-frame-", 21), "create an isolated frame filename");
    require(!space_frame_path(L"C:\\space", "../foreign-file", &screenshot), "reject paths as frame IDs");
    RoUninitialize();
}

static void test_status(void)
{
    const char stamp[] = "2026-11-18T01:00:00Z";
    SpaceTime now;
    require(space_parse_utc(stamp, sizeof(stamp) - 1, &now), "parse status fixture clock");
    const char record[] = "at=2026-11-18T01:00:00Z\r\nsession=9\npid=345\nstatus=old\nstatus=ready\n";
    require(space_status_matches(record, 9, 345, now), "accept current authenticated session and worker record");
    require(!space_status_matches(record, 1, 345, now) && !space_status_matches(record, 9, 346, now),
        "require matching session and PID");
    require(!space_status_matches(record, 9, 345, now + 7 * SPACE_SECOND), "reject stale status");
    require(space_field_equal(space_field(record, "status"), "ready"), "read final key value");
}

typedef struct {
    unsigned moves, presses, releases;
    bool verify;
} Mouse;

static bool move(void *context)
{
    ++((Mouse *)context)->moves;
    return true;
}

static bool verify(void *context)
{
    return ((Mouse *)context)->verify;
}

static bool left(void *context, bool down)
{
    Mouse *mouse = context;
    if (down) ++mouse->presses;
    else ++mouse->releases;
    return true;
}

static void test_point_loss(void)
{
    const char missing_old[] = "pointConfirmed=False\npointLoss=place-changed\npointLossId=old";
    const struct {
        const char *record, *confirmation;
        SpacePointLoss expected;
    } cases[] = {
        {missing_old, "old", SPACE_POINT_PLACE_CHANGED},
        {missing_old, "new", SPACE_POINT_KEPT},
        {missing_old, "", SPACE_POINT_KEPT},
        {"pointConfirmed=True\npointPaused=True\npointLoss=place-changed\npointLossId=new", "new", SPACE_POINT_KEPT},
        {"pointConfirmed=False\npointLoss=player-changed\npointLossId=new", "new", SPACE_POINT_PLAYER_CHANGED},
        {"pointConfirmed=False\npointLoss=unknown\npointLossId=new", "new", SPACE_POINT_KEPT},
        {"pointConfirmed=False\npointLoss=place-changed", "new", SPACE_POINT_KEPT},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        require(space_channel_point_loss(cases[i].record, cases[i].confirmation) == cases[i].expected,
            "only the named confirmation can be invalidated by a recognized loss");
}

static void test_clicks(void)
{
    const SIZE frame = { 1280, 720 };
    require(space_allows_point(frame, frame, (POINT){0, 0}) &&
        !space_allows_point(frame, frame, (POINT){1280, 720}) &&
        !space_allows_point(frame, (SIZE){1281, 720}, (POINT){0, 0}), "check point and unchanged client geometry");
    SpaceClick click = {0};
    Mouse mouse = { .verify = true };
    const SpacePointerBackend pointer = { &mouse, move, verify, left };
    space_click_tick(&click, 1000, true, &pointer);
    space_click_tick(&click, 1049, true, &pointer);
    require(mouse.moves == 1 && mouse.presses == 0, "settle the pointer before pressing");
    space_click_tick(&click, 1050, true, &pointer);
    require(click.down&& mouse.presses == 1 && mouse.releases == 0, "press after validation");
    require(space_click_tick(&click, 1150, true, &pointer) == SPACE_CLICK_SENT &&
        !click.down && mouse.releases == 1, "release and report sent");
    space_click_tick(&click, 1999, true, &pointer);
    require(mouse.moves == 1, "wait one second between clicks");
    space_click_tick(&click, 2000, true, &pointer);
    mouse.verify = false;
    require(space_click_tick(&click, 2050, true, &pointer) == SPACE_CLICK_UNAVAILABLE && mouse.presses == 1,
        "moving pointer cancels the click");
    mouse.verify = true;
    space_click_tick(&click, 2169, true, &pointer);
    require(mouse.moves == 2, "wait briefly before retrying a failed click");
    space_click_tick(&click, 2170, true, &pointer);
    require(mouse.moves == 3, "retry promptly after an unavailable click");
    space_click_tick(&click, 3000, false, &pointer);
    require(!click.down && !click.moved, "disabled pointer releases its state");
    DWORD session;
    require(ProcessIdToSessionId(GetCurrentProcessId(), &session), "read test desktop session");
    if (!space_workspace_session()) {
        SpaceShutdown *shutdown = space_shutdown_create(session, true, 1000);
        require(shutdown && space_shutdown_poll(shutdown, 1300) == SPACE_SHUTDOWN_FAILED,
            "workspace shutdown refuses the main desktop");
        space_shutdown_free(shutdown);
    }
}

int main(void)
{
    test_messages();
    test_status();
    test_point_loss();
    test_clicks();
    printf("%u workspace checks passed\n", checks);
    return EXIT_SUCCESS;
}
