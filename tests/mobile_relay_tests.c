#include "mobile_alerts.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* Fake the asynchronous job boundary. These tests never call the external services. */
struct SpaceMobileJob { SpaceMobileResult result; SpaceMobileJobType type; };

static unsigned sends, pauses, pings, cloud_checks;
static unsigned configuration;
static bool online = true;
static bool probe_unknown;
static bool hold_pause, hold_cloud_check;
static SpaceTime now;
static SpaceMobileError send_error;
static SpaceMobileError pause_error, ping_error, verification_error;
static char sent[16][600];

static _Noreturn void fail(const char *why)
{
    fprintf(stderr, "%s\n", why);
    exit(EXIT_FAILURE);
}

#define check(test, why) do { if (!(test)) fail(why); } while (0)

bool space_mobile_load(const wchar_t *path, SpaceMobileSettings *out)
{
    check(!wcscmp(path, L"relay-test"), "the relay reads only the test settings");
    *out = (SpaceMobileSettings){.phone = true, .cloud = true};
    snprintf(out->ping_url, sizeof(out->ping_url), "fixture-%u", configuration);
    return true;
}

SpaceMobileJob *space_mobile_job(SpaceMobileJobType type, const SpaceMobileSettings *settings,
    const char *text)
{
    check(type == SPACE_JOB_NETWORK || (settings && settings->phone), "phone jobs use the active binding");
    SpaceMobileJob *job = calloc(1, sizeof(*job));
    check(job, "allocate fake job");
    job->type = type;
    switch (type) {
    case SPACE_JOB_NETWORK:
        job->result.network = probe_unknown ? SPACE_MOBILE_NETWORK_UNKNOWN :
            online ? SPACE_MOBILE_NETWORK_ONLINE : SPACE_MOBILE_NETWORK_OFFLINE;
        break;
    case SPACE_JOB_PING:
        ++pings;
        job->result.error = ping_error;
        if (!ping_error) job->result.pinged = now;
        break;
    case SPACE_JOB_CHECK: ++cloud_checks; job->result.error = verification_error; break;
    case SPACE_JOB_SEND:
        check(text && sends < sizeof(sent) / sizeof(sent[0]), "record the fake outgoing notice");
        strcpy_s(sent[sends], sizeof(sent[sends]), text);
        ++sends;
        job->result.error = online ? send_error : SPACE_MOBILE_CONNECTION;
        break;
    case SPACE_JOB_PAUSE:
        ++pauses;
        job->result.error = pause_error;
        break;
    case SPACE_JOB_PHONE:
        break;
    default:
        fail("unexpected async job");
    }
    return job;
}

void space_mobile_job_free(SpaceMobileJob *job)
{
    free(job);
}

bool space_mobile_collect(SpaceMobileJob **job, SpaceMobileResult *out)
{
    if (!*job || (hold_pause && (*job)->type == SPACE_JOB_PAUSE) ||
        (hold_cloud_check && (*job)->type == SPACE_JOB_CHECK)) return false;
    *out = (*job)->result;
    space_mobile_job_free(*job);
    *job = NULL;
    return true;
}

static void tick_clock(SpaceRelay *relay, unsigned wall_seconds, unsigned steady_seconds)
{
    const SpaceTime start = UINT64_C(134100000000000000);
    now = start + wall_seconds * SPACE_SECOND;
    space_relay_tick(relay, now, (uint64_t)steady_seconds * 1000);
}

static void tick(SpaceRelay *relay, unsigned seconds) { tick_clock(relay, seconds, seconds); }

static void check_pause_retry(SpaceMobileError error, unsigned expected_attempts)
{
    pauses = 0;
    pause_error = error;
    SpaceRelay *relay = space_relay_create(L"relay-test");
    check(relay, "create a relay with a configured cloud check");
    space_relay_stop(relay, "");
    for (unsigned t = 0; t < 30; ++t)
        tick(relay, t);
    check(pauses == expected_attempts && space_relay_stopped(relay) &&
        space_relay_pause_error(relay) == error, "finish after a permanent error or the retry limit");
    space_relay_free(relay);
}

static void check_pause_queue(void)
{
    pauses = 0;
    pause_error = SPACE_MOBILE_TIMEOUT;
    SpaceRelay *relay = space_relay_create(L"relay-test");
    check(relay, "create a relay for two obsolete cloud checks");
    ++configuration;
    space_relay_reload(relay);
    ++configuration;
    space_relay_reload(relay);
    space_relay_stop(relay, "");
    tick(relay, 0);
    pause_error = SPACE_MOBILE_OK;
    tick(relay, 1);
    check(pauses == 2, "a later pause starts during the first request's backoff");
    tick(relay, 2);
    tick(relay, 3);
    tick(relay, 4);
    tick(relay, 5);
    check(pauses == 4 && space_relay_stopped(relay), "all outstanding pauses eventually complete");
    space_relay_free(relay);
}

static void set_network(SpaceMobileNetwork network)
{
    probe_unknown = network == SPACE_MOBILE_NETWORK_UNKNOWN;
    online = network != SPACE_MOBILE_NETWORK_OFFLINE;
}

static void check_network_transitions(void)
{
    const struct {SpaceMobileNetwork before, after; bool outage;} cases[] = {
        {SPACE_MOBILE_NETWORK_ONLINE, SPACE_MOBILE_NETWORK_ONLINE, false},
        {SPACE_MOBILE_NETWORK_ONLINE, SPACE_MOBILE_NETWORK_UNKNOWN, false},
        {SPACE_MOBILE_NETWORK_ONLINE, SPACE_MOBILE_NETWORK_OFFLINE, true},
        {SPACE_MOBILE_NETWORK_UNKNOWN, SPACE_MOBILE_NETWORK_ONLINE, false},
        {SPACE_MOBILE_NETWORK_UNKNOWN, SPACE_MOBILE_NETWORK_UNKNOWN, false},
        {SPACE_MOBILE_NETWORK_UNKNOWN, SPACE_MOBILE_NETWORK_OFFLINE, true},
        {SPACE_MOBILE_NETWORK_OFFLINE, SPACE_MOBILE_NETWORK_ONLINE, false},
        {SPACE_MOBILE_NETWORK_OFFLINE, SPACE_MOBILE_NETWORK_UNKNOWN, false},
        {SPACE_MOBILE_NETWORK_OFFLINE, SPACE_MOBILE_NETWORK_OFFLINE, false},
    };
    for (unsigned held = 0; held <= 1; ++held) {
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
            sends = pauses = 0;
            hold_pause = held != 0;
            SpaceRelay *relay = space_relay_create(L"relay-test");
            check(relay, "create transition fixture");
            if (hold_pause) {
                ++configuration;
                space_relay_reload(relay);
            }
            set_network(cases[i].before);
            tick(relay, 0);
            tick(relay, 1);
            wchar_t notice[512];
            check(!space_relay_desktop(relay, now, notice, 512), "a single offline sample never alerts");
            tick(relay, 2);
            tick(relay, 3);
            check(space_relay_desktop(relay, now, notice, 512) ==
                (cases[i].before == SPACE_MOBILE_NETWORK_OFFLINE), "only a confirmed initial offline state alerts");
            set_network(cases[i].after);
            for (unsigned t = 14; t <= 17; ++t) tick(relay, t);
            check(space_relay_desktop(relay, now, notice, 512) == cases[i].outage,
                "only entering an offline state alerts, even while a cloud pause is running");
            check(pauses == held, "network transitions leave the in-flight cloud pause alone");
            space_relay_free(relay);
        }
    }
    hold_pause = false;
}

static void check_unknown_during_outage(void)
{
    const struct {SpaceMobileNetwork state; bool outage;} steps[] = {
        {SPACE_MOBILE_NETWORK_OFFLINE, true},
        {SPACE_MOBILE_NETWORK_UNKNOWN, false},
        {SPACE_MOBILE_NETWORK_OFFLINE, false},
        {SPACE_MOBILE_NETWORK_ONLINE, false},
        {SPACE_MOBILE_NETWORK_OFFLINE, true},
    };
    sends = 0;
    SpaceRelay *relay = space_relay_create(L"relay-test");
    check(relay, "create outage sequence fixture");
    for (unsigned i = 0; i < sizeof(steps) / sizeof(steps[0]); ++i) {
        const unsigned when = i * 61;
        set_network(steps[i].state);
        for (unsigned t = when; t <= when + 3; ++t) tick(relay, t);
        wchar_t notice[512];
        check(space_relay_desktop(relay, now, notice, 512) == steps[i].outage,
            "uncertainty does not end a confirmed outage; confirmed recovery rearms the alert");
    }
    space_relay_free(relay);
}

static void check_cloud_heartbeat_independence(void)
{
    set_network(SPACE_MOBILE_NETWORK_ONLINE);
    sends = pings = cloud_checks = 0;
    hold_cloud_check = true;
    SpaceRelay *relay = space_relay_create(L"relay-test");
    check(relay, "create a heartbeat fixture with slow cloud verification");
    tick(relay, 0);
    tick(relay, 1);
    check(pings == 1 && cloud_checks == 1, "first heartbeat and verification are separate jobs");
    tick_clock(relay, 0, 20);
    check(pings == 1, "heartbeat waits for its monotonic deadline");
    ping_error = SPACE_MOBILE_TIMEOUT;
    tick_clock(relay, 0, 21);
    tick_clock(relay, 0, 22);
    wchar_t status[216];
    space_relay_status(relay, now, true, status, sizeof(status) / sizeof(status[0]));
    check(pings == 2 && cloud_checks == 1 && wcsstr(status, L"Cloud: retrying heartbeat"),
        "the clock change and stuck verification do not prevent a heartbeat, and a timeout is shown accurately");
    tick_clock(relay, 0, 26);
    check(pings == 2, "a failed heartbeat waits five seconds");
    ping_error = SPACE_MOBILE_OK;
    tick_clock(relay, 0, 27);
    tick_clock(relay, 0, 28);
    check(pings == 3 && cloud_checks == 1 && !sends, "heartbeat retry succeeds without waiting for verification or sending a false phone alert");
    hold_cloud_check = false;
    tick(relay, 29);
    space_relay_status(relay, now, true, status, sizeof(status) / sizeof(status[0]));
    check(wcsstr(status, L"Cloud: enabled"), "verification completes independently after heartbeat recovery");
    space_relay_free(relay);
}

static void check_cloud_error_messages(void)
{
    const struct {
        SpaceMobileError ping, verification;
        const wchar_t *english, *chinese;
    } cases[] = {
        {SPACE_MOBILE_NOT_FOUND, SPACE_MOBILE_OK, L"heartbeat URL not found", L"心跳地址不存在"},
        {SPACE_MOBILE_UNAUTHORIZED, SPACE_MOBILE_OK, L"heartbeat rejected", L"服务拒绝接收心跳"},
        {SPACE_MOBILE_FORBIDDEN, SPACE_MOBILE_OK, L"heartbeat rejected", L"服务拒绝接收心跳"},
        {SPACE_MOBILE_LIMITED, SPACE_MOBILE_OK, L"heartbeat rate limited", L"心跳请求过于频繁"},
        {SPACE_MOBILE_TIMEOUT, SPACE_MOBILE_OK, L"retrying heartbeat", L"正在补发心跳"},
        {SPACE_MOBILE_OK, SPACE_MOBILE_FORBIDDEN, L"check API key permissions", L"请核对 API Key 权限"},
    };
    set_network(SPACE_MOBILE_NETWORK_ONLINE);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        cloud_checks = 0;
        ping_error = cases[i].ping;
        verification_error = cases[i].verification;
        SpaceRelay *relay = space_relay_create(L"relay-test");
        check(relay, "create a cloud error fixture");
        tick(relay, 0);
        tick(relay, 1);
        check(cloud_checks == 1, "verification starts even without a successful heartbeat");
        wchar_t status[216];
        space_relay_status(relay, now, true, status, sizeof(status) / sizeof(status[0]));
        check(wcsstr(status, cases[i].english), "display the heartbeat or verification failure in English");
        space_relay_status(relay, now, false, status, sizeof(status) / sizeof(status[0]));
        check(wcsstr(status, cases[i].chinese), "display the heartbeat or verification failure in Chinese");
        space_relay_free(relay);
    }
    ping_error = verification_error = SPACE_MOBILE_OK;
}

int main(void)
{
    SpaceRelay *relay = space_relay_create(L"relay-test");
    check(relay, "create relay with a fake binding");
    wchar_t status[216], desktop[512];
    tick(relay, 0);
    tick(relay, 1);
    tick(relay, 2);
    space_relay_status(relay, now, true, status, sizeof(status) / sizeof(status[0]));
    check(wcsstr(status, L"Phone: enabled") && wcsstr(status, L"Cloud: enabled"), "show a verified phone and cloud binding");

    online = false;
    for (unsigned t = 3; t <= 7; ++t) tick(relay, t);
    space_relay_queue(relay, "Roblox disconnected.", now);
    space_relay_queue(relay, "Roblox disconnected.", now);
    space_relay_status(relay, now, true, status, sizeof(status) / sizeof(status[0]));
    check(sends == 1 && wcsstr(status, L"Phone: waiting for internet") && wcsstr(status, L"Cloud alerts in approx. 01:53"),
        "failed delivery stays queued and the cloud countdown remains visible");
    check(space_relay_desktop(relay, now, desktop, sizeof(desktop) / sizeof(desktop[0])) &&
        wcsstr(desktop, L"Internet disconnected") && wcsstr(desktop, L"Roblox disconnected."),
        "local notice contains the computer and game outage");
    check(!space_relay_desktop(relay, now, desktop, sizeof(desktop) / sizeof(desktop[0])),
        "consume and throttle the local notice");

    online = true;
    send_error = SPACE_MOBILE_TIMEOUT;
    for (unsigned t = 8; t <= 11; ++t) tick(relay, t);
    check(sends == 2 && strstr(sent[0], "Internet disconnected"), "retry even while the network probe still reports offline");
    tick(relay, 12);
    space_relay_status(relay, now, true, status, sizeof(status) / sizeof(status[0]));
    check(sends == 2 && wcsstr(status, L"Phone: retrying delivery"), "back off after a failed send");
    send_error = SPACE_MOBILE_OK;
    for (unsigned t = 13; t <= 17; ++t) tick(relay, t);
    check(sends == 4 && !strcmp(sent[0], sent[1]) && !strcmp(sent[0], sent[2]) && strstr(sent[3], "Roblox disconnected."),
        "retry the same message and send the duplicate Roblox event only once");

    pause_error = SPACE_MOBILE_TIMEOUT;
    space_relay_stop(relay, "Workspace closed.");
    tick(relay, 18);
    check(pauses == 1 && sends == 5 && strstr(sent[4], "Workspace closed.") && !space_relay_stopped(relay),
        "request the cloud pause and final notice before exit");
    tick(relay, 19);
    check(!space_relay_stopped(relay), "a failed pause does not count as stopped");
    pause_error = SPACE_MOBILE_OK;
    tick(relay, 21);
    tick(relay, 22);
    check(pauses == 2, "retry the failed pause");
    check(space_relay_stopped(relay), "finish once the final jobs complete");
    space_relay_free(relay);
    check_pause_retry(SPACE_MOBILE_UNAUTHORIZED, 1);
    check_pause_retry(SPACE_MOBILE_FORBIDDEN, 1);
    check_pause_retry(SPACE_MOBILE_NOT_FOUND, 1);
    check_pause_retry(SPACE_MOBILE_CONFLICT, 1);
    check_pause_retry(SPACE_MOBILE_CONNECTION, 3);
    check_pause_retry(SPACE_MOBILE_LIMITED, 3);
    check_pause_queue();
    probe_unknown = true;
    sends = 0;
    relay = space_relay_create(L"relay-test");
    check(relay, "create a relay with an inconclusive network probe");
    tick(relay, 0);
    tick(relay, 1);
    check(!space_relay_desktop(relay, now, desktop, sizeof(desktop) / sizeof(desktop[0])) && !sends,
        "an unavailable notification endpoint does not create a computer outage notice");
    space_relay_free(relay);
    check_network_transitions();
    check_unknown_during_outage();
    check_cloud_heartbeat_independence();
    check_cloud_error_messages();
    return EXIT_SUCCESS;
}
