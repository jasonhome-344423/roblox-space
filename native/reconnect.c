#include "reconnect.h"

#include <windows.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    const char *data;
    size_t length;
} Text;

#define TEXT_LITERAL(value) ((Text){value, sizeof(value) - 1})

enum { JOIN_TIMEOUT_SECONDS = 90, STABLE_CONNECTION_SECONDS = 60, MAX_BACKOFF_SECONDS = 180 };

static bool digit(char ch)
{
    return ch >= '0' && ch <= '9';
}

static char lower_ascii(char ch)
{
    return ch >= 'A' && ch <= 'Z' ? (char)(ch + 'a' - 'A') : ch;
}

static bool word(char ch)
{
    return digit(ch) || (lower_ascii(ch) >= 'a' && lower_ascii(ch) <= 'z') || ch == '_';
}

static bool space_char(char ch)
{
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

static Text trim(Text text)
{
    while (text.length && space_char(*text.data)) {
        ++text.data;
        --text.length;
    }
    while (text.length && space_char(text.data[text.length - 1]))
        --text.length;
    return text;
}

static size_t find_char(Text text, char ch)
{
    const char *found = memchr(text.data, ch, text.length);
    return found ? (size_t)(found - text.data) : text.length;
}

static Text after(Text text, size_t count)
{
    return (Text){ text.data + count, text.length - count };
}

static bool starts(Text text, Text prefix)
{
    return text.length >= prefix.length && !memcmp(text.data, prefix.data, prefix.length);
}

static bool equal(Text text, Text expected)
{
    return text.length == expected.length && starts(text, expected);
}

static bool equal_case(Text left, Text right)
{
    if (left.length != right.length)
        return false;
    for (size_t i = 0; i < left.length; ++i)
        if (lower_ascii(left.data[i]) != lower_ascii(right.data[i]))
            return false;
    return true;
}

static bool drop_prefix(Text *text, Text prefix)
{
    if (text->length < prefix.length ||
        !equal_case((Text){ text->data, prefix.length }, prefix))
        return false;
    *text = trim(after(*text, prefix.length));
    return true;
}

static bool decimal(Text text, int *result)
{
    int number = 0;
    if (!text.length)
        return false;
    for (size_t i = 0; i < text.length; ++i) {
        if (!digit(text.data[i]))
            return false;
        const int value = text.data[i] - '0';
        if (number > (INT_MAX - value) / 10)
            return false;
        number = number * 10 + value;
    }
    *result = number;
    return true;
}

static Text leading_digits(Text text)
{
    size_t i = 0;
    while (i < text.length && digit(text.data[i]))
        ++i;
    return (Text){ text.data, i };
}

bool space_parse_utc(const char *text, size_t size, SpaceTime *out)
{
    int year, month, day, hour, minute, second;
    if (size < 20 || size > 30 || text[size - 1] != 'Z' ||
        text[4] != '-' || text[7] != '-' || text[10] != 'T' ||
        text[13] != ':' || text[16] != ':' ||
        !decimal((Text){ text, 4 }, &year) || year < 1601 ||
        !decimal((Text){ text + 5, 2 }, &month) || month < 1 || month > 12 ||
        !decimal((Text){ text + 8, 2 }, &day) || day < 1 || day > 31 ||
        !decimal((Text){ text + 11, 2 }, &hour) || hour > 23 ||
        !decimal((Text){ text + 14, 2 }, &minute) || minute > 59 ||
        !decimal((Text){ text + 17, 2 }, &second) || second > 59)
        return false;

    SYSTEMTIME calendar = {0};
    calendar.wYear = (WORD)year;
    calendar.wMonth = (WORD)month;
    calendar.wDay = (WORD)day;
    calendar.wHour = (WORD)hour;
    calendar.wMinute = (WORD)minute;
    calendar.wSecond = (WORD)second;
    FILETIME filetime;
    SYSTEMTIME restored;
    if (!SystemTimeToFileTime(&calendar, &filetime) ||
        !FileTimeToSystemTime(&filetime, &restored) || restored.wDay != calendar.wDay ||
        restored.wMonth != calendar.wMonth || restored.wYear != calendar.wYear)
        return false;
    unsigned fraction = 0;
    if (size != 20) {
        if (size < 22 || text[19] != '.')
            return false;
        const size_t digits = size - 21;
        for (size_t i = 0; i < digits; ++i) {
            const char ch = text[20 + i];
            if (!digit(ch))
                return false;
            if (i < 7)
                fraction = fraction * 10 + (unsigned)(ch - '0');
        }
        for (size_t i = digits; i < 7; ++i)
            fraction *= 10;
    }
    *out = (((SpaceTime)filetime.dwHighDateTime << 32) | filetime.dwLowDateTime) + fraction;
    return true;
}

bool space_format_utc(SpaceTime time, bool precise, char out[SPACE_TIMESTAMP_CAPACITY])
{
    const FILETIME value = { (DWORD)time, (DWORD)(time >> 32) };
    SYSTEMTIME calendar;
    if (!FileTimeToSystemTime(&value, &calendar) || calendar.wYear > 9999)
        return false;
    const unsigned fraction = (unsigned)(time % SPACE_SECOND);
    const int result = snprintf(out, SPACE_TIMESTAMP_CAPACITY,
        "%04u-%02u-%02uT%02u:%02u:%02u.%0*uZ",
        (unsigned)calendar.wYear, (unsigned)calendar.wMonth, (unsigned)calendar.wDay,
        (unsigned)calendar.wHour, (unsigned)calendar.wMinute, (unsigned)calendar.wSecond,
        precise ? 7 : 3, precise ? fraction : fraction / 10000);
    return result > 0 && result < SPACE_TIMESTAMP_CAPACITY;
}

static bool is_place(Text text)
{
    return text.length && text.length < SPACE_PLACE_CAPACITY && text.data[0] != '0' &&
        leading_digits(text).length == text.length;
}

static void copy_place(char out[SPACE_PLACE_CAPACITY], Text value)
{
    memmove(out, value.data, value.length);
    out[value.length] = '\0';
}

bool space_place_from_input(const char *input, char out[SPACE_PLACE_CAPACITY])
{
    Text text = trim((Text){ input, strlen(input) });
    if (is_place(text)) {
        copy_place(out, text);
        return true;
    }
    const Text scheme = TEXT_LITERAL("https://");
    if (text.length < scheme.length || !equal_case((Text){ text.data, scheme.length }, scheme))
        return false;
    const Text address = after(text, scheme.length);
    const size_t slash = find_char(address, '/');
    if (slash == address.length)
        return false;
    const Text host = { address.data, slash };
    if (!equal_case(host, TEXT_LITERAL("roblox.com")) && !equal_case(host, TEXT_LITERAL("www.roblox.com")) &&
        !equal_case(host, TEXT_LITERAL("roblox.com:443")) && !equal_case(host, TEXT_LITERAL("www.roblox.com:443")))
        return false;
    text = after(address, slash);
    text.length = find_char(text, '#');
    const size_t separator = find_char(text, '?');
    const Text path = { text.data, separator };
    Text query = separator == text.length ? TEXT_LITERAL("") : after(text, separator + 1);
    Text place = TEXT_LITERAL("");
    while (query.length) {
        const size_t amp = find_char(query, '&');
        const Text item = { query.data, amp };
        const size_t eq = find_char(item, '=');
        if (eq < item.length) {
            const Text key = { item.data, eq };
            const Text value = after(item, eq + 1);
            if (equal_case(key, TEXT_LITERAL("privateServerLinkCode")) ||
                equal_case(key, TEXT_LITERAL("linkCode")) || equal_case(key, TEXT_LITERAL("accessCode")) ||
                equal_case(key, TEXT_LITERAL("code")))
                return false;
            if (!place.length && equal_case(key, TEXT_LITERAL("placeId")) && is_place(value))
                place = value;
        }
        if (amp == query.length)
            break;
        query = after(query, amp + 1);
    }
    if (!equal(path, TEXT_LITERAL("/games/start")) && !equal(path, TEXT_LITERAL("/games/start/"))) {
        const Text game_path = TEXT_LITERAL("/games/");
        if (!starts(path, game_path))
            return false;
        place = after(path, game_path.length);
        place.length = find_char(place, '/');
    }
    if (!is_place(place))
        return false;
    copy_place(out, place);
    return true;
}

static bool server_connection_lost(Text body)
{
    const bool has_reason = drop_prefix(&body, TEXT_LITERAL("Client has been disconnected with reason:")) ||
        (drop_prefix(&body, TEXT_LITERAL("Lost connection with reason")) && drop_prefix(&body, TEXT_LITERAL(":")));
    if (!has_reason)
        return false;
    if (body.length && body.data[body.length - 1] == '.')
        --body.length;
    return equal(body, TEXT_LITERAL("Lost connection to the game server, please reconnect")) ||
        equal(body, TEXT_LITERAL("Disconnected from game, please reconnect"));
}

SpaceLogEvent space_parse_log_line(const char *bytes, size_t size)
{
    SpaceLogEvent event = {0};
    Text line = { bytes, size };
    if (starts(line, TEXT_LITERAL("\xef\xbb\xbf")))
        line = after(line, 3);
    const size_t first = find_char(line, '[');
    const size_t end = find_char(line, ']');
    if (first == line.length || end == line.length || end <= first)
        return event;
    const Text tag = { line.data + first, end - first + 1 };
    Text body = trim(after(line, end + 1));
    const size_t comma = find_char(line, ',');
    if (comma < first && comma < 40)
        space_parse_utc(line.data, comma, &event.at);

    if (equal(tag, TEXT_LITERAL("[FLog::Output]"))) {
        const Text join = TEXT_LITERAL("! Joining game '");
        const Text place = TEXT_LITERAL("' place ");
        if (!starts(body, join))
            return event;
        body = after(body, join.length);
        const size_t quote = find_char(body, '\'');
        if (!quote || !starts(after(body, quote), place))
            return event;
        body = after(body, quote + place.length);
        const Text digits = leading_digits(body);
        if (is_place(digits) && (digits.length == body.length || !word(body.data[digits.length]))) {
            event.signal = SPACE_SIGNAL_JOINING;
            copy_place(event.place, digits);
        }
    } else if (equal(tag, TEXT_LITERAL("[FLog::SingleSurfaceApp]"))) {
        const Text leave = TEXT_LITERAL("leaveUGCGameInternal");
        if (starts(body, leave) && (leave.length == body.length ||
            (body.data[leave.length] && strchr(": (", body.data[leave.length]))))
            event.signal = SPACE_SIGNAL_MANUAL_LEAVE;
    } else if (equal(tag, TEXT_LITERAL("[FLog::Network]")) || equal(tag, TEXT_LITERAL("[DFLog::RbxTransportDummyClient]"))) {
        if (equal(tag, TEXT_LITERAL("[FLog::Network]"))) {
            if (starts(body, TEXT_LITERAL("serverId:"))) {
                event.signal = SPACE_SIGNAL_CONNECTED;
                return event;
            }
            if (server_connection_lost(body)) {
                event.signal = SPACE_SIGNAL_RETRYABLE;
                return event;
            }
        }
        if (drop_prefix(&body, TEXT_LITERAL("Disconnected from server for reason:")))
            drop_prefix(&body, TEXT_LITERAL("Player:"));
        else if (!drop_prefix(&body, TEXT_LITERAL("Sending disconnect with reason:")) &&
            !drop_prefix(&body, TEXT_LITERAL("Disconnection Notification. Reason:")))
            return event;
        const Text digits = leading_digits(body);
        if (!decimal(digits, &event.code) || (digits.length != body.length && word(body.data[digits.length]))) {
            event.code = 0;
            return event;
        }
        switch (event.code) {
        case 285: event.signal = SPACE_SIGNAL_MANUAL_LEAVE; break;
        case 260: case 261: case 262: case 266: case 274:
        case 275: case 277: case 278: case 279: case 288:
            event.signal = SPACE_SIGNAL_RETRYABLE;
            break;
        default: event.signal = SPACE_SIGNAL_BLOCKED; break;
        }
    }
    return event;
}

const char *space_monitor_status_code(SpaceMonitorStatus status)
{
    static const char *const names[] = {
        "stopped", "waiting", "joining", "connected", "disconnected", "left", "pending",
        "offline", "retrying", "timed-out", "missing-place", "blocked", "launch-failed"
    };
    return (unsigned)status < sizeof(names) / sizeof(names[0]) ? names[status] : "";
}

static int clamp(int value, int low, int high)
{
    if (value < low)
        return low;
    return value > high ? high : value;
}

void space_reconnect_init(SpaceReconnect *monitor)
{
    memset(monitor, 0, sizeof(*monitor));
    monitor->delay_seconds = 2;
}

bool space_reconnect_configure(SpaceReconnect *monitor, const char *fixed_place, int delay_seconds)
{
    const Text target = { fixed_place, strlen(fixed_place) };
    if (target.length && !is_place(target))
        return false;
    copy_place(monitor->fixed_place, target);
    monitor->delay_seconds = clamp(delay_seconds, 1, 180);
    return true;
}

static void clear_connection(SpaceMonitorState *state)
{
    state->pending = state->in_flight = state->connected = false;
}

void space_reconnect_start(SpaceReconnect *monitor, SpaceTime now)
{
    clear_connection(&monitor->state);
    monitor->state.enabled = true;
    monitor->state.attempts = 0;
    monitor->state.status = SPACE_MONITOR_WAITING;
    monitor->started = now;
    monitor->last_launch = monitor->last_observed = 0;
    monitor->have_log_state = monitor->disconnect_open = monitor->recovering = false;
}

void space_reconnect_stop(SpaceReconnect *monitor)
{
    clear_connection(&monitor->state);
    monitor->recovering = false;
    monitor->state.enabled = false;
    monitor->state.status = SPACE_MONITOR_STOPPED;
}

static void record_disconnect(SpaceReconnect *monitor, int code, SpaceTime now)
{
    if (monitor->disconnect_open)
        return;
    monitor->disconnect_open = true;
    ++monitor->state.disconnect_number;
    monitor->state.disconnect_at = now;
    monitor->state.disconnect_code = code;
}

static void schedule(SpaceReconnect *monitor, SpaceTime now)
{
    SpaceMonitorState *state = &monitor->state;
    if (!state->enabled || state->pending)
        return;
    int delay = monitor->delay_seconds;
    for (int i = 1; i < state->attempts && delay < MAX_BACKOFF_SECONDS; ++i)
        delay *= 2;
    monitor->due = now + (SpaceTime)clamp(delay, 1, MAX_BACKOFF_SECONDS) * SPACE_SECOND;
    monitor->recovering = true;
    state->pending = true;
    state->status = SPACE_MONITOR_PENDING;
}

static void observe_place_and_time(SpaceReconnect *monitor, const SpaceLogEvent *event)
{
    if (event->place[0])
        memcpy(monitor->state.place, event->place, sizeof(event->place));
    if (event->at > monitor->last_observed)
        monitor->last_observed = event->at;
}

void space_reconnect_apply(SpaceReconnect *monitor, const SpaceLogEvent *event, SpaceTime now)
{
    SpaceMonitorState *state = &monitor->state;
    if (state->enabled && event->at && (event->at < monitor->started ||
        (monitor->recovering && event->at < monitor->last_launch)))
        return;
    if (event->place[0])
        memcpy(state->place, event->place, sizeof(event->place));
    if (!state->enabled || event->signal == SPACE_SIGNAL_NONE)
        return;
    monitor->have_log_state = true;
    if (event->at > monitor->last_observed)
        monitor->last_observed = event->at;
    switch (event->signal) {
    case SPACE_SIGNAL_JOINING:
        clear_connection(state);
        state->in_flight = true;
        monitor->deadline = now + JOIN_TIMEOUT_SECONDS * SPACE_SECOND;
        state->status = SPACE_MONITOR_JOINING;
        break;
    case SPACE_SIGNAL_CONNECTED:
        monitor->disconnect_open = false;
        monitor->recovering = false;
        if (!state->connected)
            monitor->stable_since = now;
        clear_connection(state);
        state->connected = true;
        state->status = SPACE_MONITOR_CONNECTED;
        break;
    case SPACE_SIGNAL_RETRYABLE:
        if (state->status == SPACE_MONITOR_LEFT || (event->at && event->at < monitor->last_launch))
            break;
        record_disconnect(monitor, event->code, now);
        state->connected = state->in_flight = false;
        schedule(monitor, now);
        break;
    case SPACE_SIGNAL_MANUAL_LEAVE:
        /* Code 285 can be cleanup of the client that just lost its connection. */
        if (monitor->recovering && event->code == 285)
            break;
        monitor->disconnect_open = false;
        monitor->recovering = false;
        state->attempts = 0;
        clear_connection(state);
        state->status = SPACE_MONITOR_LEFT;
        break;
    case SPACE_SIGNAL_BLOCKED:
        record_disconnect(monitor, event->code, now);
        space_reconnect_stop(monitor);
        state->status = SPACE_MONITOR_BLOCKED;
        break;
    default: break;
    }
}

static bool fresh_event(const SpaceLogEvent *event, SpaceTime started, SpaceTime previous)
{
    return event->at && event->at >= started && event->at > previous;
}

static void restore_history(SpaceReconnect *monitor, const SpaceLogEvent *events, size_t count,
    SpaceTime now, SpaceTime previous)
{
    SpaceMonitorState *state = &monitor->state;
    clear_connection(state);
    monitor->have_log_state = true;
    state->status = SPACE_MONITOR_WAITING;
    for (size_t i = 0; i < count; ++i) {
        const SpaceLogEvent *event = events + i;
        if (fresh_event(event, monitor->started, previous))
            continue;
        observe_place_and_time(monitor, event);
        switch (event->signal) {
        case SPACE_SIGNAL_JOINING: state->status = SPACE_MONITOR_WAITING; break;
        case SPACE_SIGNAL_CONNECTED:
            state->status = SPACE_MONITOR_CONNECTED;
            monitor->stable_since = now;
            break;
        case SPACE_SIGNAL_RETRYABLE: case SPACE_SIGNAL_BLOCKED: state->status = SPACE_MONITOR_DISCONNECTED; break;
        case SPACE_SIGNAL_MANUAL_LEAVE: state->status = SPACE_MONITOR_LEFT; break;
        default: break;
        }
    }
    state->connected = state->status == SPACE_MONITOR_CONNECTED;
}

void space_reconnect_snapshot(SpaceReconnect *monitor, const SpaceLogEvent *events,
    size_t count, SpaceTime now, bool live_process)
{
    SpaceMonitorState *state = &monitor->state;
    if (!state->enabled)
        return;
    for (size_t i = count; i > 0; --i) {
        if (events[i - 1].signal == SPACE_SIGNAL_JOINING) {
            events += i - 1;
            count -= i - 1;
            break;
        }
    }
    const SpaceTime previous = monitor->last_observed;
    if (!monitor->have_log_state && !state->pending && !state->in_flight && live_process)
        restore_history(monitor, events, count, now, previous);
    if (!state->place[0]) {
        for (size_t i = 0; i < count; ++i)
            if (events[i].place[0])
                memcpy(state->place, events[i].place, sizeof(state->place));
    }
    for (size_t i = 0; i < count; ++i)
        if (fresh_event(events + i, monitor->started, previous))
            space_reconnect_apply(monitor, events + i, now);
}

void space_reconnect_process_closed(SpaceReconnect *monitor)
{
    SpaceMonitorState *state = &monitor->state;
    if (!state->enabled)
        return;
    if (state->connected && !state->pending && !state->in_flight)
        state->status = SPACE_MONITOR_WAITING;
    state->connected = false;
}

void space_reconnect_manual(SpaceReconnect *monitor, SpaceTime now)
{
    if (!monitor->state.enabled)
        space_reconnect_start(monitor, now);
    clear_connection(&monitor->state);
    monitor->state.attempts = 0;
    schedule(monitor, now);
    monitor->due = now;
}

void space_reconnect_tick(SpaceReconnect *monitor, SpaceTime now, SpaceReconnectNetwork network,
    SpaceLaunchGame launch, void *context)
{
    SpaceMonitorState *state = &monitor->state;
    if (!state->enabled)
        return;
    if (state->connected && now >= monitor->stable_since + STABLE_CONNECTION_SECONDS * SPACE_SECOND)
        state->attempts = 0;
    if (state->in_flight && now >= monitor->deadline) {
        clear_connection(state);
        state->status = SPACE_MONITOR_TIMED_OUT;
        if (monitor->recovering && monitor->disconnect_open)
            schedule(monitor, now);
        else
            monitor->recovering = false;
    }
    if (!state->pending || now < monitor->due || network == SPACE_NETWORK_CHECKING)
        return;
    if (network != SPACE_NETWORK_ONLINE) {
        state->status = SPACE_MONITOR_OFFLINE;
        return;
    }
    const char *target = monitor->fixed_place[0] ? monitor->fixed_place : state->place;
    if (!is_place((Text){ target, strlen(target) })) {
        clear_connection(state);
        monitor->recovering = false;
        state->status = SPACE_MONITOR_MISSING_PLACE;
        return;
    }
    clear_connection(state);
    state->in_flight = true;
    if (state->attempts < INT_MAX)
        ++state->attempts;
    monitor->deadline = now + JOIN_TIMEOUT_SECONDS * SPACE_SECOND;
    monitor->last_launch = now;
    state->status = SPACE_MONITOR_RETRYING;
    if (!launch(context, target)) {
        clear_connection(state);
        state->status = SPACE_MONITOR_LAUNCH_FAILED;
        if (monitor->recovering && monitor->disconnect_open)
            schedule(monitor, now);
        else
            monitor->recovering = false;
    }
}
