#ifndef SPACE_APP_LOG_H
#define SPACE_APP_LOG_H

#include "win_support.h"

typedef struct {
    const wchar_t *path;
    const char *component;
    bool initialized;
} SpaceLog;

void space_log_write(SpaceLog *log, const char *event);

#endif
