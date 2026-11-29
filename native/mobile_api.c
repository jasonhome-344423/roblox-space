#define COBJMACROS
#include "mobile_api_response.h"
#include "space_json.h"

#include <math.h>
#include <netlistmgr.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <winhttp.h>

typedef struct { DWORD status; SpaceBytes body; } Response;

bool space_mobile_enable_fast_fallback(HINTERNET session)
{
    BOOL enabled = TRUE;
    return WinHttpSetOption(session, WINHTTP_OPTION_IPV6_FAST_FALLBACK, &enabled, sizeof(enabled)) != FALSE;
}

static SpaceMobileError request(const wchar_t *host, const wchar_t *method, const wchar_t *path,
    const char *body, const char *key, int timeout, Response *response)
{
    *response = (Response){0};
    HINTERNET transport = WinHttpOpen(L"Roblox Space", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    HINTERNET server = NULL, query = NULL;
    SpaceMobileError error = SPACE_MOBILE_CONNECTION;
    const size_t limit = 1024 * 1024;
    if (!transport || !WinHttpSetTimeouts(transport, timeout, timeout, timeout, timeout))
        goto network_error;
    /* An older WinHTTP can still make requests using its default connection behavior. */
    if (!space_mobile_enable_fast_fallback(transport)) {
        static volatile LONG reported;
        const DWORD code = GetLastError();
        if (!InterlockedCompareExchange(&reported, 1, 0)) {
            wchar_t message[100];
            swprintf(message, 100, L"Roblox Space: WinHTTP IPv6 fast fallback unavailable (error=%lu).\n", code);
            OutputDebugStringW(message);
        }
    }
    server = WinHttpConnect(transport, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!server) goto network_error;
    query = WinHttpOpenRequest(server, method, path, NULL, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!query || !WinHttpSetOption(query, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect)))
        goto network_error;
    wchar_t headers[300] = L"";
    const size_t size = body ? strlen(body) : 0;
    if (size) wcscpy_s(headers, 300, L"Content-Type: application/json; charset=utf-8\r\n");
    if (key && *key) {
        const size_t at = wcslen(headers);
        if (swprintf(headers + at, 300 - at, L"X-Api-Key: %hs\r\n", key) < 0)
            goto finish;
    }
    if (!WinHttpSendRequest(query, headers[0] ? headers : WINHTTP_NO_ADDITIONAL_HEADERS, (DWORD)wcslen(headers),
        (void *)body, (DWORD)size, (DWORD)size, 0) || !WinHttpReceiveResponse(query, NULL))
        goto network_error;
    DWORD bytes = sizeof(response->status);
    if (!WinHttpQueryHeaders(query, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &response->status, &bytes, WINHTTP_NO_HEADER_INDEX))
        goto network_error;
    while (wcscmp(method, L"HEAD")) {
        DWORD ready;
        if (!WinHttpQueryDataAvailable(query, &ready))
            goto network_error;
        if (!ready) break;
        if (ready > limit - response->body.size) {
            error = SPACE_MOBILE_RESPONSE;
            goto finish;
        }
        char *next = realloc(response->body.data, response->body.size + ready + 1);
        if (!next) goto finish;
        response->body.data = next;
        DWORD read;
        if (!WinHttpReadData(query, next + response->body.size, ready, &read))
            goto network_error;
        response->body.size += read;
        next[response->body.size] = '\0';
        if (!read) break;
    }
    error = SPACE_MOBILE_OK;
    goto finish;
network_error:
    if (GetLastError() == ERROR_WINHTTP_TIMEOUT) error = SPACE_MOBILE_TIMEOUT;
finish:
    if (query) WinHttpCloseHandle(query);
    if (server) WinHttpCloseHandle(server);
    if (transport) WinHttpCloseHandle(transport);
    if (error) space_bytes_free(&response->body);
    return error;
}

SpaceMobileError space_mobile_http_error(DWORD status)
{
    if (status >= 200 && status < 300) return SPACE_MOBILE_OK;
    switch (status) {
    case 401: return SPACE_MOBILE_UNAUTHORIZED;
    case 403: return SPACE_MOBILE_FORBIDDEN;
    case 404: return SPACE_MOBILE_NOT_FOUND;
    case 408: return SPACE_MOBILE_TIMEOUT;
    case 409: return SPACE_MOBILE_CONFLICT;
    case 429: return SPACE_MOBILE_LIMITED;
    default: return status >= 500 ? SPACE_MOBILE_CONNECTION : SPACE_MOBILE_RESPONSE;
    }
}

static SpaceMobileError telegram(const char *token, const wchar_t *method, const char *body, SpaceBytes *result)
{
    *result = (SpaceBytes){0};
    if (!space_bot_token(token))
        return SPACE_MOBILE_SETTINGS;
    wchar_t path[260];
    if (swprintf(path, 260, L"/bot%hs/%ls", token, method) < 0)
        return SPACE_MOBILE_SETTINGS;
    Response reply;
    SpaceMobileError error = request(L"api.telegram.org", L"POST", path, body, NULL, 2500, &reply);
    if (!error) error = space_mobile_http_error(reply.status);
    if (!error) {
        SpaceJson *json = space_json_parse(reply.body.data, reply.body.size);
        bool ok;
        if (!json || !space_json_bool(json, L"ok", false, &ok))
            error = SPACE_MOBILE_RESPONSE;
        else if (!ok) {
            double code;
            error = space_json_number(json, L"error_code", 400, &code) && isfinite(code) ?
                space_mobile_http_error((DWORD)fmin(fmax(code, 400), 599)) : SPACE_MOBILE_RESPONSE;
        }
        space_json_free(json);
    }
    if (error) space_bytes_free(&reply.body);
    else *result = reply.body;
    return error;
}

const wchar_t *space_mobile_error(SpaceMobileError reason, bool english)
{
    switch (reason) {
    case SPACE_MOBILE_SETTINGS: return english ? L"Check the bot token, binding and cloud credentials." : L"请核对机器人 Token、绑定和云端密钥。";
    case SPACE_MOBILE_TIMEOUT: return english ? L"Connection timed out. Try again shortly." : L"连接超时，请稍后重试。";
    case SPACE_MOBILE_UNAUTHORIZED: return english ? L"The service rejected the credentials." : L"服务拒绝了密钥，请核对资料。";
    case SPACE_MOBILE_FORBIDDEN: return english ? L"Check bot permissions or the project API key." : L"请检查机器人权限或项目 API Key。";
    case SPACE_MOBILE_CONFLICT: return english ? L"Use a dedicated Telegram bot for Roblox Space." : L"请使用只供 Roblox 空间使用的机器人。";
    case SPACE_MOBILE_LIMITED: return english ? L"Too many requests. Try again shortly." : L"操作过于频繁，请稍后重试。";
    case SPACE_MOBILE_NOT_FOUND: return english ? L"The service could not find this resource." : L"服务找不到这项配置，请核对地址。";
    case SPACE_MOBILE_BINDING: return english ? L"Open the bot in Telegram and press Start before finishing." : L"请先在 Telegram 打开机器人并点 Start。";
    case SPACE_MOBILE_SCHEDULE: return english ? L"Set Period and Grace Time to 1 minute and turn off Manual Resume." : L"请把周期和宽限期都设为 1 分钟，并关闭手动恢复。";
    case SPACE_MOBILE_PAUSED: return english ? L"The cloud check is paused." : L"云端检查仍处于暂停状态。";
    case SPACE_MOBILE_CHANNEL: return english ? L"Enable a Telegram integration on this check." : L"请为这项检查启用 Telegram 渠道。";
    case SPACE_MOBILE_CLOUD_STATUS: return english ? L"Healthchecks has not confirmed the check is online." : L"Healthchecks 尚未确认检查在线。";
    case SPACE_MOBILE_RESPONSE: return english ? L"The service returned an invalid response." : L"服务返回了无法识别的内容。";
    default: return english ? L"Connection failed. Check your internet connection and settings." : L"连接失败，请检查网络和设置。";
    }
}

static bool safe_username(const char *name)
{
    if (strlen(name) < 5)
        return false;
    for (; *name; ++name)
        if (!(*name >= 'a' && *name <= 'z') && !(*name >= 'A' && *name <= 'Z') &&
            !(*name >= '0' && *name <= '9') && *name != '_')
            return false;
    return true;
}

bool space_telegram_bot_reply(const char *text, size_t length, char username[33])
{
    SpaceJson *json = space_json_parse(text, length), *bot = space_json_child(json, L"result");
    bool is_bot;
    const bool valid = bot && space_json_text(bot, L"username", username, 33) && safe_username(username) &&
        space_json_bool(bot, L"is_bot", false, &is_bot) && is_bot;
    space_json_free(bot);
    space_json_free(json);
    return valid;
}

SpaceMobileError space_telegram_bot(const char *token, char username[33])
{
    SpaceBytes reply;
    const SpaceMobileError error = telegram(token, L"getMe", "{}", &reply);
    if (error) return error;
    const bool valid = space_telegram_bot_reply(reply.data, reply.size, username);
    space_bytes_free(&reply);
    return valid ? SPACE_MOBILE_OK : SPACE_MOBILE_RESPONSE;
}

static bool good_nonce(const char *nonce)
{
    if (strlen(nonce) != 36 || strncmp(nonce, "rbx_", 4)) return false;
    for (const char *p = nonce + 4; *p; ++p)
        if (!(*p >= '0' && *p <= '9') && !(*p >= 'a' && *p <= 'f')) return false;
    return true;
}

static char *trim(char *text)
{
    while (*text && strchr(" \t\r\n", *text)) ++text;
    size_t length = strlen(text);
    while (length && strchr(" \t\r\n", text[length - 1])) text[--length] = '\0';
    return text;
}

bool space_telegram_chat(const char *reply, size_t length, const char *nonce, char chat[20])
{
    if (!good_nonce(nonce)) return false;
    SpaceJson *json = space_json_parse(reply, length);
    if (!json) return false;
    char expected[45];
    snprintf(expected, sizeof(expected), "/start %s", nonce);
    bool found = false;
    for (UINT32 i = 0; i < 100; ++i) {
        SpaceJson *event;
        if (!space_json_array_object(json, L"result", i, &event)) break;
        SpaceJson *item = space_json_child(event, L"message"), *account = space_json_child(item, L"chat");
        char text[4097], type[16];
        double id;
        if (item && account && space_json_text(item, L"text", text, sizeof(text)) &&
            !strcmp(trim(text), expected) && space_json_text(account, L"type", type, sizeof(type)) && !strcmp(type, "private") &&
            space_json_number(account, L"id", 0, &id) && id > 0 && id <= 4503599627370495.0 && floor(id) == id) {
            snprintf(chat, 20, "%lld", (long long)id);
            found = true;
        }
        space_json_free(account);
        space_json_free(item);
        space_json_free(event);
    }
    space_json_free(json);
    return found;
}

SpaceMobileError space_bind_telegram(const char *token, const char *nonce, char chat[20])
{
    if (!good_nonce(nonce)) return SPACE_MOBILE_BINDING;
    SpaceBytes reply;
    const SpaceMobileError error = telegram(token, L"getUpdates",
        "{\"offset\":-100,\"limit\":100,\"timeout\":0,\"allowed_updates\":[\"message\"]}", &reply);
    if (error) return error;
    const bool valid = space_telegram_chat(reply.data, reply.size, nonce, chat);
    space_bytes_free(&reply);
    return valid ? SPACE_MOBILE_OK : SPACE_MOBILE_BINDING;
}

SpaceMobileError space_send_telegram(const SpaceMobileSettings *settings, const char *text)
{
    if (!space_chat_id(settings->chat) || !*text || strlen(text) > 4096) return SPACE_MOBILE_SETTINGS;
    SpaceJson *packet = space_json_create();
    SpaceBytes body = {0}, reply = {0};
    const bool ready = packet && space_json_set_text(packet, L"chat_id", settings->chat) &&
        space_json_set_text(packet, L"text", text) && space_json_serialize(packet, &body);
    space_json_free(packet);
    const SpaceMobileError result = ready ? telegram(settings->token, L"sendMessage", body.data, &reply) : SPACE_MOBILE_RESPONSE;
    space_bytes_free(&reply);
    space_bytes_free(&body);
    return result;
}

static bool cloud_path(const SpaceMobileSettings *settings, const wchar_t *suffix, wchar_t path[128])
{
    const char *id = space_check_id(settings->ping_url);
    return settings->cloud && id && space_mobile_valid(settings) &&
        swprintf(path, 128, L"/api/v3/checks/%hs%ls", id, suffix) > 0;
}

static SpaceMobileError request_ok(const wchar_t *host, const wchar_t *method, const wchar_t *path,
    const char *key, int timeout, Response *reply)
{
    SpaceMobileError result = request(host, method, path, NULL, key, timeout, reply);
    if (!result) result = space_mobile_http_error(reply->status);
    if (result) space_bytes_free(&reply->body);
    return result;
}

SpaceMobileError space_ping_cloud(const SpaceMobileSettings *settings)
{
    wchar_t path[128];
    if (!cloud_path(settings, L"", path)) return SPACE_MOBILE_SETTINGS;
    swprintf(path, 128, L"/%hs", space_check_id(settings->ping_url));
    Response reply;
    const SpaceMobileError result = request_ok(L"hc-ping.com", L"POST", path, NULL, 2500, &reply);
    space_bytes_free(&reply.body);
    return result;
}

SpaceMobileError space_pause_cloud(const SpaceMobileSettings *settings)
{
    wchar_t path[128];
    if (!cloud_path(settings, L"/pause", path)) return SPACE_MOBILE_SETTINGS;
    Response reply;
    const SpaceMobileError result = request_ok(L"healthchecks.io", L"POST", path, settings->cloud_key, 2000, &reply);
    space_bytes_free(&reply.body);
    return result;
}

static bool channel_assigned(const char *list, const char *value)
{
    const size_t length = strlen(value);
    while (*list) {
        while (*list && strchr(" \t\r\n", *list)) ++list;
        const char *comma = strchr(list, ',');
        const char *end = comma ? comma : list + strlen(list);
        while (end > list && strchr(" \t\r\n", end[-1])) --end;
        if ((size_t)(end - list) == length && !memcmp(list, value, length)) return true;
        if (!comma) break;
        list = comma + 1;
    }
    return false;
}

static SpaceMobileError cloud_check_reply(const char *text, size_t length, char assigned[SPACE_CLOUD_CHANNELS_CAPACITY],
    bool checking_settings)
{
    SpaceMobileError result = SPACE_MOBILE_OK;
    char status[32];
    double period, grace;
    bool resume;
    SpaceJson *check = space_json_parse(text, length);
    if (!check || !space_json_number(check, L"timeout", 0, &period) || !space_json_number(check, L"grace", 0, &grace) ||
        !space_json_bool(check, L"manual_resume", true, &resume)) result = SPACE_MOBILE_RESPONSE;
    else if (period != 60 || grace != 60 || resume) result = SPACE_MOBILE_SCHEDULE;
    else if (!space_json_text(check, L"status", status, sizeof(status))) result = SPACE_MOBILE_RESPONSE;
    else if (!checking_settings && !strcmp(status, "paused")) result = SPACE_MOBILE_PAUSED;
    else if (!checking_settings && strcmp(status, "up") && strcmp(status, "grace")) result = SPACE_MOBILE_CLOUD_STATUS;
    else if (!space_json_text(check, L"channels", assigned, SPACE_CLOUD_CHANNELS_CAPACITY) || !*assigned)
        result = SPACE_MOBILE_CHANNEL;
    space_json_free(check);
    return result;
}

SpaceMobileError space_cloud_check_reply(const char *text, size_t length, char assigned[SPACE_CLOUD_CHANNELS_CAPACITY])
{
    return cloud_check_reply(text, length, assigned, false);
}

bool space_cloud_telegram_reply(const char *text, size_t length, const char *assigned)
{
    SpaceJson *channels = space_json_parse(text, length);
    bool assigned_telegram = false;
    const UINT32 channel_scan_limit = 4096;
    for (UINT32 i = 0; i < channel_scan_limit; ++i) {
        SpaceJson *channel;
        if (!space_json_array_object(channels, L"channels", i, &channel)) break;
        char kind[32], id[64];
        const bool found = channel && space_json_text(channel, L"kind", kind, sizeof(kind)) && !strcmp(kind, "telegram") &&
            space_json_text(channel, L"id", id, sizeof(id)) && *id && channel_assigned(assigned, id);
        space_json_free(channel);
        if (found) { assigned_telegram = true; break; }
    }
    space_json_free(channels);
    return assigned_telegram;
}

static SpaceMobileError check_cloud(const SpaceMobileSettings *settings, bool checking_settings)
{
    wchar_t path[128];
    if (!cloud_path(settings, L"", path)) return SPACE_MOBILE_SETTINGS;
    Response reply;
    SpaceMobileError result = request_ok(L"healthchecks.io", L"GET", path, settings->cloud_key, 2500, &reply);
    if (result) return result;
    char assigned[SPACE_CLOUD_CHANNELS_CAPACITY];
    result = cloud_check_reply(reply.body.data, reply.body.size, assigned, checking_settings);
    space_bytes_free(&reply.body);
    if (result) return result;
    result = request_ok(L"healthchecks.io", L"GET", L"/api/v3/channels/", settings->cloud_key, 2500, &reply);
    if (result) return result;
    const bool telegram_assigned = space_cloud_telegram_reply(reply.body.data, reply.body.size, assigned);
    space_bytes_free(&reply.body);
    return telegram_assigned ? SPACE_MOBILE_OK : SPACE_MOBILE_CHANNEL;
}

SpaceMobileError space_check_cloud(const SpaceMobileSettings *settings) { return check_cloud(settings, false); }
SpaceMobileError space_verify_cloud(const SpaceMobileSettings *settings) { return check_cloud(settings, true); }

SpaceMobileNetwork space_mobile_network(void)
{
    INetworkListManager *manager = NULL;
    if (SUCCEEDED(CoCreateInstance(&CLSID_NetworkListManager, NULL, CLSCTX_ALL, &IID_INetworkListManager, (void **)&manager))) {
        NLM_CONNECTIVITY state;
        const HRESULT result = INetworkListManager_GetConnectivity(manager, &state);
        INetworkListManager_Release(manager);
        if (SUCCEEDED(result)) {
            if (state == NLM_CONNECTIVITY_DISCONNECTED) return SPACE_MOBILE_NETWORK_OFFLINE;
            if (state & (NLM_CONNECTIVITY_IPV4_INTERNET | NLM_CONNECTIVITY_IPV6_INTERNET))
                return SPACE_MOBILE_NETWORK_ONLINE;
        }
    }
    const wchar_t *const hosts[] = {L"api.telegram.org", L"healthchecks.io"};
    for (size_t i = 0; i < sizeof(hosts) / sizeof(hosts[0]); ++i) {
        Response reply;
        const bool ready = !request(hosts[i], L"HEAD", L"/", NULL, NULL, 1200, &reply) &&
            reply.status >= 200 && reply.status != 407 && reply.status < 500;
        space_bytes_free(&reply.body);
        if (ready) return SPACE_MOBILE_NETWORK_ONLINE;
    }
    return SPACE_MOBILE_NETWORK_UNKNOWN;
}
