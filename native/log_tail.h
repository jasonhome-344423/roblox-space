#ifndef SPACE_LOG_TAIL_H
#define SPACE_LOG_TAIL_H

#include "win_support.h"

typedef struct SpaceLogTail SpaceLogTail;

typedef struct {
    bool baseline;
    SpaceLogEvent *events;
    size_t count;
    size_t capacity;
} SpaceLogRead;

SpaceLogTail *space_log_tail_create(void);
void space_log_tail_free(SpaceLogTail *tail);
bool space_log_tail_read(SpaceLogTail *tail, const wchar_t *path, bool force_baseline, SpaceLogRead *out);
void space_log_read_free(SpaceLogRead *read);
bool space_latest_player_log(const wchar_t *folder, SpaceTime process_start, SpacePath *out);

#endif
