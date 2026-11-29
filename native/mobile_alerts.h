#ifndef SPACE_MOBILE_ALERTS_H
#define SPACE_MOBILE_ALERTS_H

#include "win_support.h"

typedef struct {
    char token[184];
    char chat[20];
    char ping_url[57];
    char cloud_key[201];
    bool phone, cloud;
} SpaceMobileSettings;

typedef enum {
    SPACE_MOBILE_OK, SPACE_MOBILE_SETTINGS, SPACE_MOBILE_CONNECTION, SPACE_MOBILE_TIMEOUT,
    SPACE_MOBILE_UNAUTHORIZED, SPACE_MOBILE_FORBIDDEN, SPACE_MOBILE_CONFLICT, SPACE_MOBILE_LIMITED,
    SPACE_MOBILE_RESPONSE, SPACE_MOBILE_BINDING, SPACE_MOBILE_SCHEDULE, SPACE_MOBILE_PAUSED,
    SPACE_MOBILE_CHANNEL, SPACE_MOBILE_CLOUD_STATUS, SPACE_MOBILE_NOT_FOUND
} SpaceMobileError;

bool space_bot_token(const char *text);
bool space_chat_id(const char *text);
const char *space_check_id(const char *url);
void space_mobile_normalize(SpaceMobileSettings *settings);
bool space_mobile_valid(const SpaceMobileSettings *settings);
bool space_mobile_load(const wchar_t *path, SpaceMobileSettings *out);
bool space_mobile_save(const wchar_t *path, const SpaceMobileSettings *input);
const wchar_t *space_mobile_error(SpaceMobileError reason, bool english);
SpaceMobileError space_telegram_bot(const char *token, char username[33]);
SpaceMobileError space_bind_telegram(const char *token, const char *nonce, char chat[20]);
bool space_telegram_chat(const char *reply, size_t length, const char *nonce, char chat[20]);
SpaceMobileError space_send_telegram(const SpaceMobileSettings *settings, const char *text);
SpaceMobileError space_ping_cloud(const SpaceMobileSettings *settings);
SpaceMobileError space_check_cloud(const SpaceMobileSettings *settings);
SpaceMobileError space_verify_cloud(const SpaceMobileSettings *settings);
SpaceMobileError space_pause_cloud(const SpaceMobileSettings *settings);
typedef enum {
    SPACE_MOBILE_NETWORK_UNKNOWN, SPACE_MOBILE_NETWORK_OFFLINE, SPACE_MOBILE_NETWORK_ONLINE
} SpaceMobileNetwork;

SpaceMobileNetwork space_mobile_network(void);

typedef enum {
    SPACE_JOB_NETWORK, SPACE_JOB_PHONE, SPACE_JOB_PING, SPACE_JOB_SEND, SPACE_JOB_PAUSE,
    SPACE_JOB_BIND, SPACE_JOB_VERIFY, SPACE_JOB_CHECK
} SpaceMobileJobType;

typedef struct SpaceMobileJob SpaceMobileJob;
typedef struct {
    SpaceMobileError error;
    SpaceTime pinged;
    SpaceMobileNetwork network;
    char text[64];
} SpaceMobileResult;

SpaceMobileJob *space_mobile_job(SpaceMobileJobType type, const SpaceMobileSettings *settings,
    const char *text);
bool space_mobile_collect(SpaceMobileJob **job, SpaceMobileResult *result);
void space_mobile_job_free(SpaceMobileJob *job);

typedef struct SpaceRelay SpaceRelay;
SpaceRelay *space_relay_create(const wchar_t *settings);
void space_relay_free(SpaceRelay *relay);
void space_relay_reload(SpaceRelay *relay);
void space_relay_queue(SpaceRelay *relay, const char *text, SpaceTime now);
bool space_relay_desktop(SpaceRelay *relay, SpaceTime now, wchar_t *out, size_t size);
void space_relay_tick(SpaceRelay *relay, SpaceTime now, uint64_t steady_ms);
void space_relay_status(const SpaceRelay *relay, SpaceTime now, bool english, wchar_t *out, size_t size);
void space_relay_stop(SpaceRelay *relay, const char *message);
bool space_relay_stopped(const SpaceRelay *relay);
SpaceMobileError space_relay_pause_error(const SpaceRelay *relay);
bool space_mobile_dialog(HWND owner, const wchar_t *path, bool english);

#endif
