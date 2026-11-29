#ifndef SPACE_WORKSPACE_PROTOCOL_H
#define SPACE_WORKSPACE_PROTOCOL_H

#include "win_support.h"

#define SPACE_ACTION_CAPACITY 48
#define SPACE_MESSAGE_LIMIT 4096
#define SPACE_MESSAGE_ERROR_CAPACITY 1024
#define SPACE_CLICK_COMMAND_CAPACITY (4 + SPACE_ID_CAPACITY)

typedef struct {
    char id[SPACE_ID_CAPACITY];
    char action[SPACE_ACTION_CAPACITY];
    char error[SPACE_MESSAGE_ERROR_CAPACITY];
    bool ok;
    int x, y, width, height;
    DWORD worker_pid;
} SpaceMessage;

typedef struct {
    const char *data;
    size_t length;
} SpaceField;

bool space_message_read(const char *text, size_t size, SpaceMessage *out);
bool space_message_write(const SpaceMessage *message, SpaceBytes *out);
bool space_parse_click(const char *text, bool *enabled);
bool space_frame_path(const wchar_t *folder, const char *id, SpacePath *out);
SpaceField space_field(const char *record, const char *key);
bool space_field_equal(SpaceField field, const char *text);
bool space_field_dword(SpaceField field, DWORD *value);
bool space_timestamp_fresh(SpaceTime time, SpaceTime now);
bool space_fresh_timestamp(SpaceField timestamp, SpaceTime now);
bool space_status_matches(const char *record, DWORD session, DWORD pid, SpaceTime now);

#endif
