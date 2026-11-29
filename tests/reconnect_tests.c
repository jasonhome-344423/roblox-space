#include "reconnect.h"
#include "restart_budget.h"

#include <limits.h>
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

static SpaceLogEvent parse(const char *line)
{
    return space_parse_log_line(line, strlen(line));
}

static SpaceTime utc(const char *input)
{
    SpaceTime result = 0;
    require(space_parse_utc(input, strlen(input), &result), "parse fixture timestamp");
    return result;
}

static void parser_checks(SpaceTime now)
{
    char text[SPACE_TIMESTAMP_CAPACITY];
    char place[SPACE_PLACE_CAPACITY];
    const char *timestamp = "2026-11-18T01:00:00.1234567Z";
    SpaceTime precise = utc(timestamp);
    require(precise - now == 1234567 && space_format_utc(precise, true, text) &&
        !strcmp(text, timestamp), "keep seven digits of Windows time precision");
    require(space_format_utc(now, false, text) && !strcmp(text, "2026-11-18T01:00:00.000Z"), "format UTC");
    require(!space_parse_utc("2026-02-30T01:00:00Z", 20, &precise), "reject invalid calendar date");
    require(!space_parse_utc("2026-11-18T01:00:00+07:00", 25, &precise), "reject offset timestamp");

    SpaceLogEvent event = parse("2026-11-18T01:00:00.000Z,1,7 [FLog::Network] Sending disconnect with reason: 278");
    require(event.signal == SPACE_SIGNAL_RETRYABLE && event.at == now && event.code == 278,
        "parse timed network disconnect");
    event = parse("[FLog::Output] ! Joining game 'public' place 1234 at x");
    require(event.signal == SPACE_SIGNAL_JOINING && !strcmp(event.place, "1234"), "parse game join");
    require(parse("[FLog::Output] game text [FLog::Network] Sending disconnect with reason: 277").signal ==
        SPACE_SIGNAL_NONE, "ignore game text that mimics network messages");
    require(parse("[FLog::Output] game text [FLog::Network] serverId: fake").signal == SPACE_SIGNAL_NONE,
        "ignore game text that mimics a server ID");
    require(parse("[FLog::Network] Connection lost").signal == SPACE_SIGNAL_NONE, "ignore generic errors");
    require(parse("[FLog::Output] Client has been disconnected with reason: Lost connection to the game server, please reconnect")
        .signal == SPACE_SIGNAL_NONE, "ignore game output that imitates a connection loss");
    require(parse("[DFLog::RbxTransportDummyClient] Connection closed by server for reason: Ngtcp2: 3 (Idle Timeout)")
        .signal == SPACE_SIGNAL_NONE, "a transport-only timeout does not confirm a game disconnect");
    require(parse("[FLog::Network] Client has been disconnected with reason: Connection closed by client")
        .signal == SPACE_SIGNAL_NONE, "generic client shutdown does not notify or reconnect");
    require(parse("[FLog::Network] Sending disconnect with reason: 9999999999999").signal == SPACE_SIGNAL_NONE,
        "reject oversized errors");
    require(parse("[FLog::Network] Disconnection Notification. Reason: 285").signal == SPACE_SIGNAL_MANUAL_LEAVE,
        "leave code is not a retry");
    require(parse("[DFLog::RbxTransportDummyClient] Disconnected from server for reason: Player: 267").signal ==
        SPACE_SIGNAL_BLOCKED, "a kick needs manual input");
    require(space_place_from_input(" https://www.roblox.com/games/1234/game ", place) &&
        !strcmp(place, "1234"), "public game URL");
    require(space_place_from_input("https://www.roblox.com/games/start?placeId=321&foo=abc", place) &&
        !strcmp(place, "321"), "public Roblox start URL");
    require(!space_place_from_input("https://www.roblox.com/games/1234/?privateServerLinkCode=abc", place),
        "reject private game URLs");
    require(!space_place_from_input("https://roblox.com@other.example/games/1234", place), "reject deceptive DNS");
    require(!space_place_from_input("https://other.example/games/1234", place), "require Roblox DNS");
    require(!space_place_from_input("123456789012345678901", place), "reject oversized game IDs");
}

typedef struct {
    bool succeeds;
    unsigned count;
    char target[SPACE_PLACE_CAPACITY];
} Launches;

static bool launch_game(void *context, const char *place)
{
    Launches *launches = context;
    ++launches->count;
    memcpy(launches->target, place, strlen(place) + 1);
    return launches->succeeds;
}

static void text_disconnect_checks(void)
{
    const SpaceTime when = utc("2026-11-18T20:06:24.300Z");
    const SpaceLogEvent notices[] = {
        parse("2026-11-18T20:06:24.300Z,1,7 [FLog::Network] Client has been disconnected with reason: "
            "Lost connection to the game server, please reconnect"),
        parse("2026-11-18T20:06:24.339Z,1,7 [FLog::Network] Lost connection with reason : "
            "Lost connection to the game server, please reconnect"),
    };
    require(notices[0].signal == SPACE_SIGNAL_RETRYABLE && notices[1].signal == SPACE_SIGNAL_RETRYABLE &&
        notices[0].at == when && !notices[0].code && !notices[1].code, "recognize both Roblox text-only disconnect lines");
    SpaceReconnect monitor;
    space_reconnect_init(&monitor);
    require(space_reconnect_configure(&monitor, "123", 2), "configure the loss fixture");
    space_reconnect_start(&monitor, when - 10 * SPACE_SECOND);
    const SpaceLogEvent connected = {.signal = SPACE_SIGNAL_CONNECTED, .at = when - SPACE_SECOND};
    space_reconnect_apply(&monitor, &connected, connected.at);
    space_reconnect_apply(&monitor, &notices[0], when);
    space_reconnect_apply(&monitor, &notices[1], when + SPACE_SECOND);
    require(!monitor.state.connected && monitor.state.pending && monitor.state.disconnect_number == 1 &&
        monitor.state.disconnect_at == when && !monitor.state.disconnect_code,
        "two lines for one loss produce one notification event without an invented error code");
    Launches launches = {.succeeds = true};
    space_reconnect_tick(&monitor, when + 2 * SPACE_SECOND, SPACE_NETWORK_OFFLINE, launch_game, &launches);
    require(launches.count == 0 && monitor.state.status == SPACE_MONITOR_OFFLINE, "wait for network before reconnecting");
    space_reconnect_tick(&monitor, when + 3 * SPACE_SECOND, SPACE_NETWORK_ONLINE, launch_game, &launches);
    require(launches.count == 1 && !strcmp(launches.target, "123"), "reconnect after a confirmed text-only loss");
}

static void restored_network_checks(void)
{
    const SpaceTime when = utc("2026-11-18T21:30:08.492Z");
    const SpaceLogEvent disconnected = parse("2026-11-18T21:30:08.492Z,1,7 [FLog::Network] "
        "Client has been disconnected with reason: Disconnected from game, please reconnect");
    const SpaceLogEvent duplicate = parse("2026-11-18T21:30:08.552Z,1,7 [FLog::Network] "
        "Lost connection with reason : Disconnected from game, please reconnect");
    require(disconnected.signal == SPACE_SIGNAL_RETRYABLE && duplicate.signal == SPACE_SIGNAL_RETRYABLE &&
        disconnected.at == when && !disconnected.code && !duplicate.code, "recognize both lines from a Windows network outage");
    require(parse("[FLog::Output] Lost connection with reason : Disconnected from game, please reconnect").signal ==
        SPACE_SIGNAL_NONE, "ignore game output imitating a network outage");
    require(parse("[FLog::Network] Client has been disconnected with reason: Disconnected from game, account banned").signal ==
        SPACE_SIGNAL_NONE, "do not treat an unrelated disconnect reason as a network outage");

    SpaceReconnect monitor;
    Launches launches = {.succeeds = true};
    space_reconnect_init(&monitor);
    require(space_reconnect_configure(&monitor, "", 5), "use the last game and the configured five-second delay");
    space_reconnect_start(&monitor, when - 10 * SPACE_SECOND);
    const SpaceLogEvent joining = {.signal = SPACE_SIGNAL_JOINING, .place = "123", .at = when - 2 * SPACE_SECOND};
    const SpaceLogEvent connected = {.signal = SPACE_SIGNAL_CONNECTED, .at = when - SPACE_SECOND};
    space_reconnect_apply(&monitor, &joining, joining.at);
    space_reconnect_apply(&monitor, &connected, connected.at);
    space_reconnect_apply(&monitor, &disconnected, when);
    space_reconnect_apply(&monitor, &duplicate, duplicate.at);
    require(monitor.state.pending && monitor.state.disconnect_number == 1 && !monitor.state.connected,
        "the duplicate lines produce one pending reconnect and one notice");
    space_reconnect_tick(&monitor, when + 4 * SPACE_SECOND, SPACE_NETWORK_OFFLINE, launch_game, &launches);
    space_reconnect_tick(&monitor, when + 5 * SPACE_SECOND, SPACE_NETWORK_OFFLINE, launch_game, &launches);
    space_reconnect_tick(&monitor, when + 100 * SPACE_SECOND, SPACE_NETWORK_OFFLINE, launch_game, &launches);
    require(!launches.count && monitor.state.pending && !monitor.state.attempts &&
        monitor.state.status == SPACE_MONITOR_OFFLINE, "preserve the pending reconnect while the network is down");
    space_reconnect_tick(&monitor, when + 101 * SPACE_SECOND, SPACE_NETWORK_ONLINE, launch_game, &launches);
    require(launches.count == 1 && monitor.state.in_flight && !strcmp(launches.target, "123"),
        "recovery starts the last game immediately when the delay has already passed");
}

static void monitor_checks(SpaceTime now)
{
    SpaceReconnect monitor;
    Launches launches = { .succeeds = true };
    space_reconnect_init(&monitor);
    require(space_reconnect_configure(&monitor, "456", 2), "configure fixed place");
    require(!space_reconnect_configure(&monitor, "0", 2), "reject invalid fixed place");
    const SpaceLogEvent join = { SPACE_SIGNAL_JOINING, "123", 0, now - 30 * SPACE_SECOND };
    const SpaceLogEvent connected = { SPACE_SIGNAL_CONNECTED, "", 0, now - 29 * SPACE_SECOND };
    const SpaceLogEvent historic[] = { join, connected,
        { SPACE_SIGNAL_RETRYABLE, "", 277, now - 15 * SPACE_SECOND } };
    space_reconnect_start(&monitor, now);
    space_reconnect_snapshot(&monitor, historic, 3, now, true);
    space_reconnect_tick(&monitor, now + 3600 * SPACE_SECOND, SPACE_NETWORK_ONLINE, launch_game, &launches);
    require(!launches.count && !monitor.state.pending, "historical disconnect does not launch Roblox");
    require(!strcmp(monitor.state.place, "123"), "historical snapshot remembers its place");
    space_reconnect_start(&monitor, now);
    space_reconnect_snapshot(&monitor, historic, 2, now, true);
    require(monitor.state.connected, "restore active game connection from current log");
    space_reconnect_process_closed(&monitor);
    space_reconnect_tick(&monitor, now + 3600 * SPACE_SECOND, SPACE_NETWORK_ONLINE, launch_game, &launches);
    require(!launches.count, "process close alone does not trigger reconnect");

    SpaceLogEvent offline = { SPACE_SIGNAL_RETRYABLE, "", 277, now + SPACE_SECOND };
    const SpaceLogEvent leave = { SPACE_SIGNAL_MANUAL_LEAVE, "", 285, now + SPACE_SECOND };
    space_reconnect_apply(&monitor, &offline, offline.at);
    space_reconnect_apply(&monitor, &leave, leave.at);
    require(monitor.state.pending && monitor.state.disconnect_number == 1,
        "cleanup after a fresh disconnect preserves pending recovery");
    space_reconnect_tick(&monitor, now + 5 * SPACE_SECOND, SPACE_NETWORK_CHECKING, launch_game, &launches);
    require(!launches.count && monitor.state.status == SPACE_MONITOR_PENDING,
        "wait for a fresh probe without reporting an unconfirmed outage");
    space_reconnect_tick(&monitor, now + 5 * SPACE_SECOND, SPACE_NETWORK_OFFLINE, launch_game, &launches);
    require(!monitor.state.attempts && monitor.state.status == SPACE_MONITOR_OFFLINE,
        "offline wait consumes no attempts");
    space_reconnect_tick(&monitor, now + 5 * SPACE_SECOND, SPACE_NETWORK_ONLINE, launch_game, &launches);
    space_reconnect_apply(&monitor, &offline, now + 6 * SPACE_SECOND);
    space_reconnect_tick(&monitor, now + 8 * SPACE_SECOND, SPACE_NETWORK_ONLINE, launch_game, &launches);
    require(launches.count == 1 && !strcmp(launches.target, "456"), "one launch reuses fixed place");
    space_reconnect_process_closed(&monitor);
    space_reconnect_tick(&monitor, now + 120 * SPACE_SECOND, SPACE_NETWORK_ONLINE, launch_game, &launches);
    require(launches.count == 1 && monitor.state.pending && monitor.state.status == SPACE_MONITOR_PENDING,
        "after confirmed loss a timed out join schedules another attempt");
    offline.at = now + 121 * SPACE_SECOND;
    space_reconnect_apply(&monitor, &offline, offline.at);
    space_reconnect_tick(&monitor, offline.at + 2 * SPACE_SECOND, SPACE_NETWORK_ONLINE, launch_game, &launches);
    require(launches.count == 2 && monitor.state.attempts == 2, "new loss keeps the scheduled retry");
    offline.at += 200 * SPACE_SECOND;
    space_reconnect_apply(&monitor, &offline, offline.at);
    require(monitor.state.enabled && monitor.state.pending, "continue after repeated losses");

    space_reconnect_start(&monitor, now);
    const SpaceLogEvent same_time[] = { join,
        { SPACE_SIGNAL_CONNECTED, "", 0, now + SPACE_SECOND }, leave };
    space_reconnect_snapshot(&monitor, same_time, 3, now + SPACE_SECOND, true);
    require(monitor.state.status == SPACE_MONITOR_LEFT, "keep source order for equal timestamps");
    const SpaceLogEvent kick = { SPACE_SIGNAL_BLOCKED, "", 267, now + 3 * SPACE_SECOND };
    space_reconnect_apply(&monitor, &kick, kick.at);
    require(!monitor.state.enabled && monitor.state.status == SPACE_MONITOR_BLOCKED, "kick pauses monitoring");
    launches.succeeds = false;
    space_reconnect_manual(&monitor, now + 4 * SPACE_SECOND);
    space_reconnect_tick(&monitor, now + 4 * SPACE_SECOND, SPACE_NETWORK_ONLINE, launch_game, &launches);
    require(monitor.state.status == SPACE_MONITOR_LAUNCH_FAILED && !monitor.state.in_flight, "handle launch failure");
    require(!strcmp(space_monitor_status_code(monitor.state.status), "launch-failed"), "stable log status");
}

static void recovery_guard_checks(SpaceTime now)
{
    SpaceReconnect monitor;
    Launches launches = {0};
    const SpaceLogEvent loss = {.signal = SPACE_SIGNAL_RETRYABLE, .code = 277, .at = now + SPACE_SECOND};
    space_reconnect_init(&monitor);
    require(space_reconnect_configure(&monitor, "123", 5), "configure the recovery fixture");
    space_reconnect_start(&monitor, now);
    space_reconnect_apply(&monitor, &loss, loss.at);
    space_reconnect_tick(&monitor, now + 6 * SPACE_SECOND, SPACE_NETWORK_ONLINE, launch_game, &launches);
    space_reconnect_tick(&monitor, now + 400 * SPACE_SECOND, SPACE_NETWORK_ONLINE, launch_game, &launches);
    require(launches.count == 2 && monitor.state.pending, "retry a rejected launch after a confirmed outage");
    for (int i = 0; i < 40; ++i) {
        const SpaceTime due = monitor.due;
        space_reconnect_tick(&monitor, due - 1, SPACE_NETWORK_ONLINE, launch_game, &launches);
        require(launches.count == 2u + (unsigned)i, "respect the retry delay");
        space_reconnect_tick(&monitor, due, SPACE_NETWORK_ONLINE, launch_game, &launches);
        require(monitor.state.pending && monitor.due > due && monitor.due <= due + 180 * SPACE_SECOND &&
            monitor.state.disconnect_number == 1, "pace retries without extra disconnect notices");
    }
    monitor.state.attempts = INT_MAX;
    launches.succeeds = true;
    space_reconnect_tick(&monitor, monitor.due, SPACE_NETWORK_ONLINE, launch_game, &launches);
    require(launches.count == 43 && monitor.state.in_flight && monitor.state.attempts == INT_MAX,
        "a saturated display counter still allows recovery");
    const SpaceLogEvent recovered = {.signal = SPACE_SIGNAL_CONNECTED, .at = monitor.last_launch + SPACE_SECOND};
    space_reconnect_apply(&monitor, &recovered, recovered.at);
    space_reconnect_tick(&monitor, recovered.at + 61 * SPACE_SECOND, SPACE_NETWORK_ONLINE, launch_game, &launches);
    require(monitor.state.connected && !monitor.state.pending && !monitor.state.attempts && launches.count == 43,
        "a stable recovered connection resets the counter and stops retries");

    space_reconnect_start(&monitor, now);
    space_reconnect_apply(&monitor, &loss, loss.at);
    launches = (Launches){.succeeds = true};
    space_reconnect_tick(&monitor, now + 6 * SPACE_SECOND, SPACE_NETWORK_ONLINE, launch_game, &launches);
    const SpaceLogEvent stale = {.signal = SPACE_SIGNAL_CONNECTED, .at = now + 2 * SPACE_SECOND};
    space_reconnect_apply(&monitor, &stale, now + 7 * SPACE_SECOND);
    const SpaceLogEvent client_cleanup = {.signal = SPACE_SIGNAL_MANUAL_LEAVE, .code = 285, .at = now + 7 * SPACE_SECOND};
    space_reconnect_apply(&monitor, &client_cleanup, client_cleanup.at);
    require(monitor.state.in_flight && !monitor.state.connected, "old connection and cleanup do not cancel an in-flight reconnect");
    const SpaceLogEvent manual_leave = {.signal = SPACE_SIGNAL_MANUAL_LEAVE, .at = now + 8 * SPACE_SECOND};
    space_reconnect_apply(&monitor, &manual_leave, manual_leave.at);
    const SpaceLogEvent late_loss = {.signal = SPACE_SIGNAL_RETRYABLE, .code = 277, .at = now + 9 * SPACE_SECOND};
    space_reconnect_apply(&monitor, &late_loss, late_loss.at);
    space_reconnect_tick(&monitor, now + 120 * SPACE_SECOND, SPACE_NETWORK_ONLINE, launch_game, &launches);
    require(launches.count == 1 && !monitor.state.pending && monitor.state.status == SPACE_MONITOR_LEFT,
        "a deliberate leave cancels recovery and ignores late loss messages");

    space_reconnect_start(&monitor, now);
    const SpaceLogEvent joining = {.signal = SPACE_SIGNAL_JOINING, .place = "123", .at = now + SPACE_SECOND};
    space_reconnect_apply(&monitor, &joining, joining.at);
    space_reconnect_tick(&monitor, now + 100 * SPACE_SECOND, SPACE_NETWORK_ONLINE, launch_game, &launches);
    require(launches.count == 1 && !monitor.state.pending && monitor.state.status == SPACE_MONITOR_TIMED_OUT,
        "an ordinary first join timeout does not start an automatic recovery");
}

int main(void)
{
    const SpaceTime now = utc("2026-11-18T01:00:00Z");
    parser_checks(now);
    text_disconnect_checks();
    restored_network_checks();
    monitor_checks(now);
    recovery_guard_checks(now);
    SpaceRestartBudget attempts = {0};
    require(space_restart_take(&attempts, 100, 3, 1250) &&
        !space_restart_take(&attempts, 1349, 3, 1250) &&
        space_restart_take(&attempts, 1350, 3, 1250) &&
        space_restart_take(&attempts, 2600, 3, 1250) &&
        !space_restart_take(&attempts, 10000, 3, 1250), "bounded restart pacing");
    printf("%u reconnect and parser checks passed\n", checks);
    return EXIT_SUCCESS;
}
