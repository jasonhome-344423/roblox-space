#ifndef SPACE_MOBILE_API_RESPONSE_H
#define SPACE_MOBILE_API_RESPONSE_H

#include "mobile_alerts.h"
#include <winhttp.h>

#define SPACE_CLOUD_CHANNELS_CAPACITY 4096
SpaceMobileError space_mobile_http_error(DWORD status);
bool space_mobile_enable_fast_fallback(HINTERNET session);

bool space_telegram_bot_reply(const char *text, size_t length, char username[33]);
SpaceMobileError space_cloud_check_reply(const char *text, size_t length, char assigned[SPACE_CLOUD_CHANNELS_CAPACITY]);
bool space_cloud_telegram_reply(const char *text, size_t length, const char *assigned);

#endif
