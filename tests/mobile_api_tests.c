#include "mobile_api_response.h"

#include <roapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check(bool ok, const char *why)
{
    if (!ok) {
        fprintf(stderr, "%s\n", why);
        exit(EXIT_FAILURE);
    }
}

static void test_telegram(void)
{
    const char *identity = "{\"result\":{\"is_bot\":true,\"username\":\"roblox_fixture_bot\"}}";
    const char *not_bot = "{\"result\":{\"is_bot\":false,\"username\":\"roblox_fixture_bot\"}}";
    const char *invalid_name = "{\"result\":{\"is_bot\":true,\"username\":\"bad name\"}}";
    char username[33];
    check(space_telegram_bot_reply(identity, strlen(identity), username) &&
        !strcmp(username, "roblox_fixture_bot"), "read a valid bot identity");
    check(!space_telegram_bot_reply(not_bot, strlen(not_bot), username) &&
        !space_telegram_bot_reply(invalid_name, strlen(invalid_name), username),
        "reject human accounts and invalid Telegram usernames");

    const char nonce[] = "rbx_ffffffffffffffffffffffffffffffff";
    const char updates[] = "{\"result\":["
        "{\"message\":{\"text\":\"/start rbx_ffffffffffffffffffffffffffffffff\",\"chat\":{\"type\":\"group\",\"id\":99}}},"
        "{\"message\":{\"text\":\" /start rbx_ffffffffffffffffffffffffffffffff \","
        "\"chat\":{\"type\":\"private\",\"id\":4503599627370495}}},"
        "{\"message\":{\"text\":\"/start rbx_ffffffffffffffffffffffffffffffff\",\"chat\":{\"type\":\"private\",\"id\":4503599627370496}}},"
        "{\"message\":{\"text\":\"/start rbx_ffffffffffffffffffffffffffffffff\",\"chat\":{\"type\":\"private\",\"id\":5.5}}},"
        "{\"message\":{\"text\":\"/start rbx_00000000000000000000000000000000\",\"chat\":{\"type\":\"private\",\"id\":12}}}]}";
    char chat[20];
    check(space_telegram_chat(updates, sizeof(updates) - 1, nonce, chat) &&
        !strcmp(chat, "4503599627370495"), "bind only a matching private update with a valid integer ID");
    check(!space_telegram_chat(updates, sizeof(updates) - 1, "rbx_invalid", chat) &&
        !space_telegram_chat(updates, 20, nonce, chat), "reject invalid nonce and truncated updates");
}

static void test_cloud(void)
{
    const struct {
        const char *json;
        SpaceMobileError expected;
    } checks[] = {
        {"{\"timeout\":60,\"grace\":60,\"manual_resume\":false,\"status\":\"up\",\"channels\":\"c12, c42 \"}", SPACE_MOBILE_OK},
        {"{\"timeout\":60,\"grace\":60,\"manual_resume\":false,\"status\":\"grace\",\"channels\":\"c42\"}", SPACE_MOBILE_OK},
        {"{\"timeout\":60,\"grace\":90,\"manual_resume\":false,\"status\":\"up\",\"channels\":\"c42\"}", SPACE_MOBILE_SCHEDULE},
        {"{\"timeout\":60,\"grace\":60,\"manual_resume\":true,\"status\":\"up\",\"channels\":\"c42\"}", SPACE_MOBILE_SCHEDULE},
        {"{\"timeout\":60,\"grace\":60,\"manual_resume\":false,\"status\":\"paused\"}", SPACE_MOBILE_PAUSED},
        {"{\"timeout\":60,\"grace\":60,\"manual_resume\":false,\"status\":\"down\"}", SPACE_MOBILE_CLOUD_STATUS},
        {"{\"timeout\":60,\"grace\":60,\"manual_resume\":false,\"status\":\"up\"}", SPACE_MOBILE_CHANNEL},
        {"{broken", SPACE_MOBILE_RESPONSE},
    };
    char assigned[SPACE_CLOUD_CHANNELS_CAPACITY];
    for (size_t i = 0; i < sizeof(checks) / sizeof(checks[0]); ++i)
        check(space_cloud_check_reply(checks[i].json, strlen(checks[i].json), assigned) == checks[i].expected,
            "classify a Healthchecks response");

    const char channels[] = "{\"channels\":[null,{\"kind\":\"email\",\"id\":\"c12\"},"
        "{\"kind\":\"telegram\",\"id\":\"c42\"}]}";
    check(space_cloud_telegram_reply(channels, sizeof(channels) - 1, " c12 , c42 "),
        "accept Telegram only when its complete channel ID is assigned");
    check(!space_cloud_telegram_reply(channels, sizeof(channels) - 1, "c12,c420") &&
        !space_cloud_telegram_reply(channels, 18, "c42"), "reject partial IDs, non-Telegram channels and bad JSON");
}

static void test_fast_fallback(void)
{
    HINTERNET session = WinHttpOpen(L"Roblox Space test", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    check(session != NULL, "open WinHTTP session without contacting the network");
    if (space_mobile_enable_fast_fallback(session)) {
        puts("WinHTTP accepted the IPv6 fast fallback setting.");
    } else {
        const DWORD error = GetLastError();
        check(error == ERROR_WINHTTP_INVALID_OPTION || error == ERROR_WINHTTP_OPTION_NOT_SETTABLE ||
            error == ERROR_INVALID_PARAMETER || error == ERROR_NOT_SUPPORTED,
            "IPv6 fast fallback may be unavailable only on an unsupported WinHTTP implementation");
        printf("WinHTTP does not support the optional fast fallback (error=%lu).\n", error);
    }
    WinHttpCloseHandle(session);
}

int main(void)
{
    check(SUCCEEDED(RoInitialize(RO_INIT_MULTITHREADED)), "initialize WinRT");
    check(space_mobile_http_error(404) == SPACE_MOBILE_NOT_FOUND &&
        space_mobile_http_error(500) == SPACE_MOBILE_CONNECTION &&
        space_mobile_http_error(408) == SPACE_MOBILE_TIMEOUT &&
        space_mobile_http_error(429) == SPACE_MOBILE_LIMITED &&
        space_mobile_http_error(400) != SPACE_MOBILE_CONNECTION, "distinguish permanent HTTP errors from retryable responses");
    test_telegram();
    test_cloud();
    test_fast_fallback();
    RoUninitialize();
    return EXIT_SUCCESS;
}
