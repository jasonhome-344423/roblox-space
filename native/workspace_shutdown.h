#ifndef SPACE_WORKSPACE_SHUTDOWN_H
#define SPACE_WORKSPACE_SHUTDOWN_H

#include "win_support.h"

typedef enum { SPACE_SHUTDOWN_PENDING, SPACE_SHUTDOWN_CLOSED, SPACE_SHUTDOWN_FAILED } SpaceShutdownResult;
typedef struct SpaceShutdown SpaceShutdown;

SpaceShutdown *space_shutdown_create(DWORD session, bool fast, uint64_t now);
SpaceShutdownResult space_shutdown_poll(SpaceShutdown *shutdown, uint64_t now);
void space_shutdown_free(SpaceShutdown *shutdown);

#endif
