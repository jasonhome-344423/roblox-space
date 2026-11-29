#ifndef SPACE_RECONNECT_H
#define SPACE_RECONNECT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* UTC, in Windows FILETIME units. Zero is also the missing timestamp sentinel. */
typedef uint64_t SpaceTime;
#define SPACE_SECOND UINT64_C(10000000)
#define SPACE_PLACE_CAPACITY 21
#define SPACE_TIMESTAMP_CAPACITY 29

typedef enum {
    SPACE_SIGNAL_NONE, SPACE_SIGNAL_JOINING, SPACE_SIGNAL_CONNECTED, SPACE_SIGNAL_RETRYABLE,
    SPACE_SIGNAL_MANUAL_LEAVE, SPACE_SIGNAL_BLOCKED
} SpaceSignal;

typedef struct {
    SpaceSignal signal;
    char place[SPACE_PLACE_CAPACITY];
    int code;
    SpaceTime at;
} SpaceLogEvent;

typedef enum {
    SPACE_MONITOR_STOPPED, SPACE_MONITOR_WAITING, SPACE_MONITOR_JOINING,
    SPACE_MONITOR_CONNECTED, SPACE_MONITOR_DISCONNECTED, SPACE_MONITOR_LEFT,
    SPACE_MONITOR_PENDING, SPACE_MONITOR_OFFLINE, SPACE_MONITOR_RETRYING,
    SPACE_MONITOR_TIMED_OUT, SPACE_MONITOR_MISSING_PLACE, SPACE_MONITOR_BLOCKED,
    SPACE_MONITOR_LAUNCH_FAILED
} SpaceMonitorStatus;

typedef enum {
    SPACE_NETWORK_CHECKING, SPACE_NETWORK_OFFLINE, SPACE_NETWORK_ONLINE
} SpaceReconnectNetwork;

typedef struct {
    bool enabled;
    bool pending;
    bool in_flight;
    bool connected;
    int attempts;
    int disconnect_code;
    unsigned disconnect_number;
    SpaceTime disconnect_at;
    char place[SPACE_PLACE_CAPACITY];
    SpaceMonitorStatus status;
} SpaceMonitorState;

typedef struct {
    SpaceMonitorState state;
    char fixed_place[SPACE_PLACE_CAPACITY];
    int delay_seconds;
    SpaceTime started;
    SpaceTime due;
    SpaceTime deadline;
    SpaceTime stable_since;
    SpaceTime last_launch;
    SpaceTime last_observed;
    bool have_log_state;
    bool disconnect_open;
    bool recovering;
} SpaceReconnect;

typedef bool (*SpaceLaunchGame)(void *context, const char *place);

bool space_parse_utc(const char *text, size_t size, SpaceTime *out);
bool space_format_utc(SpaceTime time, bool precise, char out[SPACE_TIMESTAMP_CAPACITY]);
bool space_place_from_input(const char *text, char out[SPACE_PLACE_CAPACITY]);
SpaceLogEvent space_parse_log_line(const char *text, size_t size);
const char *space_monitor_status_code(SpaceMonitorStatus status);

void space_reconnect_init(SpaceReconnect *monitor);
bool space_reconnect_configure(SpaceReconnect *monitor, const char *fixed_place,
    int delay_seconds);
void space_reconnect_start(SpaceReconnect *monitor, SpaceTime now);
void space_reconnect_stop(SpaceReconnect *monitor);
void space_reconnect_apply(SpaceReconnect *monitor, const SpaceLogEvent *event, SpaceTime now);
void space_reconnect_snapshot(SpaceReconnect *monitor, const SpaceLogEvent *events,
    size_t count, SpaceTime now, bool live_process);
void space_reconnect_process_closed(SpaceReconnect *monitor);
void space_reconnect_manual(SpaceReconnect *monitor, SpaceTime now);
void space_reconnect_tick(SpaceReconnect *monitor, SpaceTime now, SpaceReconnectNetwork network,
    SpaceLaunchGame launch, void *context);

#endif
