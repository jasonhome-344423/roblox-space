#include "mobile_alerts.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

typedef struct {
    uint64_t id;
    SpaceTime at, due;
    unsigned attempts;
    char text[512];
} Notice;

typedef struct Pause {
    SpaceMobileSettings settings;
    struct Pause *next;
    SpaceTime retry_at;
    unsigned attempts;
} Pause;

enum { PAUSE_ATTEMPTS = 3, PING_INTERVAL_MS = 20000, PING_RETRY_MS = 5000 };

typedef struct {
    unsigned generation;
    uint64_t id;
    SpaceMobileJob *work;
} Job;

struct SpaceRelay {
    const wchar_t *path;
    SpaceMobileSettings config;
    Notice outbox[30];
    size_t count;
    Pause *pauses, *pause_end, *pausing;
    char desktop[512], final_message[512];
    SpaceTime offline, last_phone, last_ping, last_cloud;
    SpaceTime next_network, next_phone, next_cloud, next_desktop;
    uint64_t next_ping_ms;
    SpaceMobileNetwork network_state;
    SpaceMobileError phone_error, ping_error, cloud_error, send_error, pause_error;
    SpaceMobileJob *network, *pause, *final_notice;
    Job phone, ping, cloud, delivery;
    unsigned generation;
    uint64_t next_notice;
    bool read_error, stopping, finish, final_dispatched;
};

SpaceRelay *space_relay_create(const wchar_t *path)
{
    SpaceRelay *relay = calloc(1, sizeof(*relay));
    if (!relay) return NULL;
    relay->path = path;
    space_relay_reload(relay);
    return relay;
}

static void free_pause(Pause *pause)
{
    SecureZeroMemory(pause, sizeof(*pause));
    free(pause);
}

void space_relay_free(SpaceRelay *relay)
{
    if (!relay) return;
    SpaceMobileJob *jobs[] = {relay->network, relay->phone.work, relay->ping.work, relay->cloud.work,
        relay->delivery.work, relay->pause, relay->final_notice};
    for (size_t i = 0; i < sizeof(jobs) / sizeof(jobs[0]); ++i) space_mobile_job_free(jobs[i]);
    if (relay->pausing) free_pause(relay->pausing);
    while (relay->pauses) {
        Pause *next = relay->pauses->next;
        free_pause(relay->pauses);
        relay->pauses = next;
    }
    SecureZeroMemory(relay, sizeof(*relay));
    free(relay);
}

static void append_pause(SpaceRelay *relay, Pause *pause)
{
    pause->next = NULL;
    if (relay->pause_end) relay->pause_end->next = pause;
    else relay->pauses = pause;
    relay->pause_end = pause;
}

static void enqueue_pause(SpaceRelay *relay, const SpaceMobileSettings *settings)
{
    Pause *pause = calloc(1, sizeof(*pause));
    if (!pause) {
        relay->pause_error = SPACE_MOBILE_CONNECTION;
        return;
    }
    pause->settings = *settings;
    append_pause(relay, pause);
}

static bool same_settings(const SpaceMobileSettings *a, const SpaceMobileSettings *b)
{
    return a->phone == b->phone && a->cloud == b->cloud && !strcmp(a->token, b->token) &&
        !strcmp(a->chat, b->chat) && !strcmp(a->ping_url, b->ping_url) && !strcmp(a->cloud_key, b->cloud_key);
}

void space_relay_reload(SpaceRelay *relay)
{
    if (relay->stopping) return;
    SpaceMobileSettings next = {0};
    relay->read_error = !space_mobile_load(relay->path, &next);
    if (relay->read_error || same_settings(&next, &relay->config)) {
        SecureZeroMemory(&next, sizeof(next));
        return;
    }
    if (relay->config.phone && relay->config.cloud && (!next.cloud || strcmp(next.ping_url, relay->config.ping_url)))
        enqueue_pause(relay, &relay->config);
    if (!next.phone || strcmp(next.token, relay->config.token) || strcmp(next.chat, relay->config.chat))
        relay->count = 0;
    relay->config = next;
    SecureZeroMemory(&next, sizeof(next));
    ++relay->generation;
    relay->next_phone = relay->next_cloud = relay->next_ping_ms = 0;
    relay->last_phone = relay->last_ping = relay->last_cloud = 0;
    relay->phone_error = relay->ping_error = relay->cloud_error = relay->send_error = SPACE_MOBILE_OK;
}

static void erase_notice(SpaceRelay *relay, size_t i)
{
    --relay->count;
    memmove(relay->outbox + i, relay->outbox + i + 1, (relay->count - i) * sizeof(Notice));
}

void space_relay_queue(SpaceRelay *relay, const char *text, SpaceTime now)
{
    if (relay->stopping || !*text || strlen(text) >= sizeof(relay->desktop)) return;
    if (!*relay->desktop) strcpy_s(relay->desktop, sizeof(relay->desktop), text);
    else if (strcmp(relay->desktop, text) && strlen(relay->desktop) + strlen(text) + 1 < sizeof(relay->desktop)) {
        strcat_s(relay->desktop, sizeof(relay->desktop), "\n");
        strcat_s(relay->desktop, sizeof(relay->desktop), text);
    }
    if (!relay->config.phone) return;
    if (relay->count && !strcmp(relay->outbox[relay->count - 1].text, text) &&
        now < relay->outbox[relay->count - 1].at + 60 * SPACE_SECOND)
        return;
    if (relay->count == 30) erase_notice(relay, 0);
    Notice *notice = relay->outbox + relay->count++;
    *notice = (Notice){ .id = ++relay->next_notice, .at = now, .due = now };
    strcpy_s(notice->text, sizeof(notice->text), text);
}

bool space_relay_desktop(SpaceRelay *relay, SpaceTime now, wchar_t *out, size_t size)
{
    if (!relay->desktop[0] || now < relay->next_desktop || size > INT_MAX) return false;
    const bool ok = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, relay->desktop, -1, out, (int)size) > 0;
    relay->desktop[0] = '\0';
    relay->next_desktop = now + 10 * SPACE_SECOND;
    return ok;
}

static void observe_network(SpaceRelay *relay, SpaceMobileNetwork state, SpaceTime now)
{
    if (relay->stopping) return;
    const SpaceMobileNetwork previous = relay->network_state;
    relay->network_state = state;
    if (state == SPACE_MOBILE_NETWORK_ONLINE) {
        if (previous != SPACE_MOBILE_NETWORK_ONLINE) {
            relay->next_phone = relay->next_cloud = now;
            if (relay->offline || relay->ping_error == SPACE_MOBILE_CONNECTION || relay->ping_error == SPACE_MOBILE_TIMEOUT)
                relay->next_ping_ms = 0;
        }
        relay->offline = 0;
    } else if (state == SPACE_MOBILE_NETWORK_OFFLINE && previous == SPACE_MOBILE_NETWORK_OFFLINE && !relay->offline) {
        relay->offline = now;
        space_relay_queue(relay, "Internet disconnected / 电脑断网。Healthchecks 独立计时。", now);
    }
}

static void finish_pause(SpaceRelay *relay, SpaceMobileError error, SpaceTime now)
{
    Pause *pause = relay->pausing;
    relay->pausing = NULL;
    if ((error == SPACE_MOBILE_CONNECTION || error == SPACE_MOBILE_TIMEOUT || error == SPACE_MOBILE_LIMITED) &&
        pause->attempts < PAUSE_ATTEMPTS) {
        pause->retry_at = now + (UINT64_C(1) << pause->attempts) * SPACE_SECOND;
        append_pause(relay, pause);
    } else {
        if (error)
            relay->pause_error = error;
        free_pause(pause);
    }
}

static void start_pause(SpaceRelay *relay, SpaceTime now)
{
    if (relay->ping.work || relay->pausing)
        return;
    Pause *previous = NULL;
    for (Pause *pause = relay->pauses; pause; previous = pause, pause = pause->next) {
        if (now < pause->retry_at)
            continue;
        if (previous) previous->next = pause->next;
        else relay->pauses = pause->next;
        if (relay->pause_end == pause) relay->pause_end = previous;
        if (!relay->stopping && relay->config.cloud && !strcmp(pause->settings.ping_url, relay->config.ping_url)) {
            free_pause(pause);
            return;
        }
        relay->pausing = pause;
        ++pause->attempts;
        relay->pause = space_mobile_job(SPACE_JOB_PAUSE, &pause->settings, NULL);
        if (!relay->pause)
            finish_pause(relay, SPACE_MOBILE_CONNECTION, now);
        return;
    }
}

static void collect_network_jobs(SpaceRelay *relay, SpaceTime now, uint64_t steady_ms)
{
    SpaceMobileResult result;
    if (space_mobile_collect(&relay->network, &result) && !result.error)
        observe_network(relay, result.network, now);
    if (space_mobile_collect(&relay->phone.work, &result) && relay->phone.generation == relay->generation) {
        relay->phone_error = result.error;
        if (!result.error) relay->last_phone = now;
        relay->next_phone = now + (result.error ? 30 : 60) * SPACE_SECOND;
    }
    if (space_mobile_collect(&relay->ping.work, &result) && relay->ping.generation == relay->generation) {
        relay->ping_error = result.error;
        if (result.pinged) relay->last_ping = result.pinged;
        const bool retry_soon = result.error == SPACE_MOBILE_TIMEOUT || result.error == SPACE_MOBILE_CONNECTION;
        const unsigned delay = retry_soon ? PING_RETRY_MS : PING_INTERVAL_MS;
        relay->next_ping_ms = steady_ms + delay;
    }
    if (space_mobile_collect(&relay->cloud.work, &result) && relay->cloud.generation == relay->generation) {
        relay->cloud_error = result.error;
        if (!result.error) relay->last_cloud = now;
        relay->next_cloud = now + (result.error ? 15 : 60) * SPACE_SECOND;
    }
    if (space_mobile_collect(&relay->delivery.work, &result) && relay->delivery.generation == relay->generation) {
        for (size_t i = 0; i < relay->count; ++i) {
            Notice *notice = relay->outbox + i;
            if (notice->id != relay->delivery.id) continue;
            if (!result.error) erase_notice(relay, i);
            else {
                if (notice->attempts < 6) ++notice->attempts;
                const unsigned backoff = notice->attempts == 6 ? 60 : 1u << notice->attempts;
                notice->due = now + backoff * SPACE_SECOND;
            }
            break;
        }
        relay->send_error = result.error;
        if (!result.error) {
            relay->last_phone = now;
            relay->phone_error = SPACE_MOBILE_OK;
        }
    }
    if (space_mobile_collect(&relay->pause, &result))
        finish_pause(relay, result.error, now);
    start_pause(relay, now);
    space_mobile_collect(&relay->final_notice, &result);
}

void space_relay_tick(SpaceRelay *relay, SpaceTime now, uint64_t steady_ms)
{
    if (relay->finish) return;
    collect_network_jobs(relay, now, steady_ms);
    if (relay->stopping) {
        if (!relay->final_dispatched && !relay->delivery.work) {
            relay->final_dispatched = true;
            if (relay->config.phone && *relay->final_message)
                relay->final_notice = space_mobile_job(SPACE_JOB_SEND, &relay->config, relay->final_message);
        }
        relay->finish = relay->final_dispatched && !relay->final_notice && !relay->ping.work &&
            !relay->pause && !relay->pauses;
        return;
    }
    if (!relay->network && now >= relay->next_network) {
        relay->network = space_mobile_job(SPACE_JOB_NETWORK, NULL, NULL);
        relay->next_network = now + 2 * SPACE_SECOND;
    }
    if (!relay->config.phone) return;
    if (!relay->phone.work && now >= relay->next_phone) {
        relay->phone.generation = relay->generation;
        relay->phone.work = space_mobile_job(SPACE_JOB_PHONE, &relay->config, NULL);
        relay->next_phone = now + SPACE_SECOND;
    }
    if (relay->config.cloud && !relay->ping.work && steady_ms >= relay->next_ping_ms) {
        relay->ping.generation = relay->generation;
        relay->ping.work = space_mobile_job(SPACE_JOB_PING, &relay->config, NULL);
        relay->next_ping_ms = steady_ms + PING_RETRY_MS;
    }
    if (relay->config.cloud && !relay->cloud.work && now >= relay->next_cloud) {
        relay->cloud.generation = relay->generation;
        relay->cloud.work = space_mobile_job(SPACE_JOB_CHECK, &relay->config, NULL);
        relay->next_cloud = now + 15 * SPACE_SECOND;
    }
    while (relay->count && now >= relay->outbox[0].at + 86400 * SPACE_SECOND) erase_notice(relay, 0);
    if (!relay->delivery.work && relay->count && now >= relay->outbox[0].due) {
        Notice *notice = relay->outbox;
        char timestamp[SPACE_TIMESTAMP_CAPACITY], message[600];
        if (!space_format_utc(notice->at, false, timestamp)) return;
        snprintf(message, sizeof(message), "Roblox Space\n%s\n%s", timestamp, notice->text);
        relay->delivery.generation = relay->generation;
        relay->delivery.id = notice->id;
        relay->delivery.work = space_mobile_job(SPACE_JOB_SEND, &relay->config, message);
        if (!relay->delivery.work) notice->due = now + SPACE_SECOND;
    }
}

static const wchar_t *heartbeat_error(SpaceMobileError error, bool english)
{
    switch (error) {
    case SPACE_MOBILE_SETTINGS: return english ? L"Cloud: check heartbeat settings" : L"云端：请核对心跳设置";
    case SPACE_MOBILE_NOT_FOUND: return english ? L"Cloud: heartbeat URL not found" : L"云端：心跳地址不存在";
    case SPACE_MOBILE_UNAUTHORIZED: case SPACE_MOBILE_FORBIDDEN:
        return english ? L"Cloud: heartbeat rejected" : L"云端：服务拒绝接收心跳";
    case SPACE_MOBILE_LIMITED: return english ? L"Cloud: heartbeat rate limited" : L"云端：心跳请求过于频繁";
    case SPACE_MOBILE_CONNECTION: case SPACE_MOBILE_TIMEOUT:
        return english ? L"Cloud: retrying heartbeat" : L"云端：正在补发心跳";
    default: return english ? L"Cloud: unexpected heartbeat response" : L"云端：心跳响应异常";
    }
}

static const wchar_t *cloud_verification_error(SpaceMobileError error, bool english)
{
    switch (error) {
    case SPACE_MOBILE_UNAUTHORIZED: case SPACE_MOBILE_FORBIDDEN:
        return english ? L"Cloud: check API key permissions" : L"云端：请核对 API Key 权限";
    case SPACE_MOBILE_NOT_FOUND: return english ? L"Cloud: check not found" : L"云端：找不到检查项";
    case SPACE_MOBILE_SCHEDULE: return english ? L"Cloud: check timing settings" : L"云端：请核对提醒周期和宽限期";
    case SPACE_MOBILE_CHANNEL: return english ? L"Cloud: Telegram channel missing" : L"云端：未关联 Telegram 渠道";
    case SPACE_MOBILE_PAUSED: return english ? L"Cloud: check paused" : L"云端：检查已暂停";
    case SPACE_MOBILE_CLOUD_STATUS: return english ? L"Cloud: awaiting heartbeat confirmation" : L"云端：尚未确认收到心跳";
    default: return english ? L"Cloud: retrying verification" : L"云端：正在重新验证";
    }
}

void space_relay_status(const SpaceRelay *relay, SpaceTime now, bool english, wchar_t *out, size_t size)
{
    if (relay->read_error) {
        wcsncpy_s(out, size, english ? L"Phone alerts: check saved settings" : L"手机通知：请检查保存的设置", _TRUNCATE);
        return;
    }
    const wchar_t *phone;
    if (!relay->config.phone) phone = english ? L"Phone: not bound" : L"手机：未绑定";
    else if (relay->offline) phone = english ? L"Phone: waiting for internet" : L"手机：等待网络恢复";
    else if (relay->send_error) phone = english ? L"Phone: retrying delivery" : L"手机：通知正在重发";
    else if (relay->phone_error) phone = english ? L"Phone: retrying verification" : L"手机：正在重新验证";
    else if (relay->network_state == SPACE_MOBILE_NETWORK_UNKNOWN && !relay->last_phone)
        phone = english ? L"Phone: checking notification service" : L"手机：正在确认通知服务";
    else if (!relay->last_phone || now > relay->last_phone + 360 * SPACE_SECOND)
        phone = english ? L"Phone: verifying" : L"手机：正在验证";
    else phone = english ? L"Phone: enabled" : L"手机：已开启";
    const wchar_t *cloud;
    wchar_t countdown[80];
    if (!relay->config.cloud) cloud = english ? L"Cloud: not configured" : L"云端：未配置";
    else if (relay->offline && relay->last_ping) {
        if (now < relay->last_ping + 120 * SPACE_SECOND) {
            const unsigned left = now < relay->last_ping ? 120 : (unsigned)((relay->last_ping + 120 * SPACE_SECOND - now) / SPACE_SECOND);
            swprintf(countdown, 80, english ? L"Cloud alerts in approx. %02u:%02u" : L"云端约 %02u:%02u 后提醒",
                left / 60, left % 60);
            cloud = countdown;
        } else cloud = english ? L"Cloud: check your phone" : L"云端：请查看手机提醒";
    } else if (relay->offline) cloud = english ? L"Cloud: waiting for first heartbeat" : L"云端：尚未建立连接";
    else if (relay->ping_error) cloud = heartbeat_error(relay->ping_error, english);
    else if (relay->cloud_error) cloud = cloud_verification_error(relay->cloud_error, english);
    else if (!relay->last_ping || !relay->last_cloud || now > relay->last_ping + 75 * SPACE_SECOND ||
        now > relay->last_cloud + 150 * SPACE_SECOND) cloud = english ? L"Cloud: verifying" : L"云端：正在验证";
    else cloud = english ? L"Cloud: enabled" : L"云端：已开启";
    swprintf(out, size, L"%ls   ·   %ls", phone, cloud);
}

void space_relay_stop(SpaceRelay *relay, const char *message)
{
    if (relay->stopping) return;
    relay->stopping = true;
    strncpy_s(relay->final_message, sizeof(relay->final_message), message, _TRUNCATE);
    if (relay->config.phone && relay->config.cloud) enqueue_pause(relay, &relay->config);
}

bool space_relay_stopped(const SpaceRelay *relay) { return relay->finish; }
SpaceMobileError space_relay_pause_error(const SpaceRelay *relay) { return relay->pause_error; }
