#ifndef SPACE_MANAGER_PLATFORM_H
#define SPACE_MANAGER_PLATFORM_H

#include "win_support.h"

typedef union {
    SID alignment;
    BYTE bytes[SECURITY_MAX_SID_SIZE];
} SpaceSid;

typedef struct {
    SC_HANDLE connection, service;
    SpacePath root;
} SpaceDuo;

bool space_account_name(wchar_t name[64]);
bool space_account_sid(SpaceSid *account);
bool space_memory_integrity(void);
bool space_is_elevated(void);
bool space_process_image(HANDLE process, SpacePath *image);
bool space_process_sid(HANDLE process, SpaceSid *sid);
bool space_process_has_user(HANDLE process, const SpaceSid *account);
bool space_verify_process(DWORD pid, DWORD session, const wchar_t *image, const SpaceSid *account);
bool space_each_workspace_process(DWORD session, const wchar_t *const *images, size_t count,
    const SpaceSid *account, SpaceProcessVisitor visit, void *context);
bool space_duo_open(SpaceDuo *duo, bool control);
void space_duo_close(SpaceDuo *duo);
bool space_duo_check(const SpaceDuo *duo);
bool space_duo_enable(void);
DWORD space_duo_state(const SpaceDuo *duo);
bool space_duo_start(const SpaceDuo *duo);
bool space_duo_stop(const SpaceDuo *duo);
bool space_duo_verify_desktop(DWORD session, const SpaceSid *account);
bool space_duo_find_workspace(const SpaceDuo *duo, DWORD host_session, const SpaceSid *account,
    bool starting, DWORD *session);
bool space_duo_close_residual(const SpaceDuo *duo, DWORD session);
bool space_stream_ready(void);

#endif
