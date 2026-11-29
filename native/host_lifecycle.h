#ifndef SPACE_HOST_LIFECYCLE_H
#define SPACE_HOST_LIFECYCLE_H

#include "workspace_protocol.h"

#define SPACE_EXIT_MARKER L"space-startup-cancel-"

typedef enum { SPACE_EXIT_ALL, SPACE_EXIT_KEEP_DUO } SpaceExit;

typedef struct {
    DWORD session;
    SpaceTime at;
} SpaceWorkspaceReady;

typedef struct {
    const wchar_t *folder;
    char id[SPACE_ID_CAPACITY];
    HANDLE owner;
} SpaceLifecycle;

const char *space_exit_request(SpaceExit mode);
SpaceExit space_parse_exit(const char *text);
bool space_exit_confirmed(SpaceExit mode, const SpaceMessage *reply);
bool space_parse_workspace_ready(const char *text, size_t size, const char *id,
    DWORD host_session, SpaceTime now, SpaceWorkspaceReady *out);
bool space_lifecycle_path(const SpaceLifecycle *lifecycle, const wchar_t *prefix, SpacePath *out);
bool space_lifecycle_start(SpaceLifecycle *lifecycle, const wchar_t *application, bool cleanup_only);
bool space_lifecycle_stop(const SpaceLifecycle *lifecycle, SpaceExit mode);
bool space_lifecycle_running(const SpaceLifecycle *lifecycle);
bool space_lifecycle_ready(const SpaceLifecycle *lifecycle, SpaceTime now, SpaceWorkspaceReady *out);
bool space_lifecycle_message(const SpaceLifecycle *lifecycle, const wchar_t *prefix, SpaceMessage *out);
void space_lifecycle_forget(SpaceLifecycle *lifecycle);

#endif
