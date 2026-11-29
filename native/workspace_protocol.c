#include "workspace_protocol.h"
#include "space_json.h"

#include <limits.h>
#include <math.h>
#include <string.h>
#include <wchar.h>

static bool coordinate(SpaceJson *json, const wchar_t *key, int *out)
{
    double value;
    if (!space_json_number(json, key, 0, &value) || !isfinite(value) ||
        value < INT_MIN || value > INT_MAX || floor(value) != value)
        return false;
    *out = (int)value;
    return true;
}

bool space_message_read(const char *text, size_t size, SpaceMessage *out)
{
    if (!size || size > SPACE_MESSAGE_LIMIT)
        return false;
    SpaceJson *json = space_json_parse(text, size);
    if (!json)
        return false;
    SpaceMessage message = {0};
    double pid = 0;
    const bool ok = space_json_text(json, L"Id", message.id, sizeof(message.id)) &&
        space_valid_id(message.id) &&
        space_json_text(json, L"Action", message.action, sizeof(message.action)) &&
        space_json_text(json, L"Error", message.error, sizeof(message.error)) &&
        space_json_bool(json, L"Ok", false, &message.ok) &&
        coordinate(json, L"X", &message.x) && coordinate(json, L"Y", &message.y) &&
        coordinate(json, L"Width", &message.width) && coordinate(json, L"Height", &message.height) &&
        space_json_number(json, L"WorkerPid", 0, &pid) && isfinite(pid) &&
        pid >= 0 && pid <= MAXDWORD && floor(pid) == pid;
    space_json_free(json);
    if (ok) {
        message.worker_pid = (DWORD)pid;
        *out = message;
    }
    return ok;
}

bool space_message_write(const SpaceMessage *message, SpaceBytes *out)
{
    *out = (SpaceBytes){0};
    if (!space_valid_id(message->id))
        return false;
    SpaceJson *json = space_json_create();
    if (!json)
        return false;
    const bool ok = space_json_set_text(json, L"Id", message->id) &&
        space_json_set_text(json, L"Action", message->action) &&
        space_json_set_text(json, L"Error", message->error) &&
        space_json_set_bool(json, L"Ok", message->ok) &&
        space_json_set_number(json, L"X", message->x) && space_json_set_number(json, L"Y", message->y) &&
        space_json_set_number(json, L"Width", message->width) && space_json_set_number(json, L"Height", message->height) &&
        (!message->worker_pid || space_json_set_number(json, L"WorkerPid", message->worker_pid)) &&
        space_json_serialize(json, out);
    space_json_free(json);
    return ok;
}

bool space_parse_click(const char *text, bool *enabled)
{
    if (!strncmp(text, "on|", 3) && space_valid_id(text + 3)) {
        *enabled = true;
        return true;
    }
    if (!strncmp(text, "off|", 4) && space_valid_id(text + 4)) {
        *enabled = false;
        return true;
    }
    return false;
}

bool space_frame_path(const wchar_t *folder, const char *id, SpacePath *out)
{
    if (!space_valid_id(id))
        return false;
    wchar_t name[sizeof("space-frame-") - 1 + 32 + sizeof(".png")] = L"space-frame-";
    size_t length = wcslen(name);
    for (size_t i = 0; id[i]; ++i) {
        const char ch = id[i];
        if (ch != '-')
            name[length++] = (wchar_t)(ch >= 'A' && ch <= 'F' ? ch + 'a' - 'A' : ch);
    }
    wmemcpy(name + length, L".png", sizeof(".png"));
    return space_path_join(out, folder, name);
}

SpaceField space_field(const char *record, const char *key)
{
    SpaceField field = {0};
    const size_t key_size = strlen(key);
    while (*record) {
        const char *newline = strchr(record, '\n');
        const char *end = newline ? newline : record + strlen(record);
        if (end > record && end[-1] == '\r')
            --end;
        if ((size_t)(end - record) > key_size && record[key_size] == '=' &&
            !memcmp(record, key, key_size))
            field = (SpaceField){ record + key_size + 1, (size_t)(end - record) - key_size - 1 };
        if (!newline)
            break;
        record = newline + 1;
    }
    return field;
}

bool space_field_equal(SpaceField field, const char *text)
{
    const size_t length = strlen(text);
    return field.data && field.length == length && !memcmp(field.data, text, length);
}

bool space_field_dword(SpaceField field, DWORD *value)
{
    DWORD result = 0;
    if (!field.length)
        return false;
    for (size_t i = 0; i < field.length; ++i) {
        const unsigned digit = (unsigned)(field.data[i] - '0');
        if (digit > 9 || result > (MAXDWORD - digit) / 10)
            return false;
        result = result * 10 + digit;
    }
    *value = result;
    return true;
}

bool space_timestamp_fresh(SpaceTime time, SpaceTime now)
{
    return time &&
        (time < now ? now - time <= 6 * SPACE_SECOND : time - now <= 2 * SPACE_SECOND);
}

bool space_fresh_timestamp(SpaceField stamp, SpaceTime now)
{
    SpaceTime time;
    return stamp.length && space_parse_utc(stamp.data, stamp.length, &time) && space_timestamp_fresh(time, now);
}

bool space_status_matches(const char *record, DWORD session, DWORD pid, SpaceTime now)
{
    DWORD check;
    return session && pid && space_fresh_timestamp(space_field(record, "at"), now) &&
        space_field_dword(space_field(record, "session"), &check) && check == session &&
        space_field_dword(space_field(record, "pid"), &check) && check == pid;
}
