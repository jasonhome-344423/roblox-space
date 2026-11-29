#ifndef SPACE_SETUP_ACCOUNT_H
#define SPACE_SETUP_ACCOUNT_H

#include "manager_platform.h"
#include <lm.h>

typedef NET_API_STATUS (NET_API_FUNCTION *SpaceAddUser)(LPCWSTR, DWORD, LPBYTE, LPDWORD);

bool space_account_enabled(void);
bool space_setup_owner(DWORD pid, SpaceTime started, SpaceSid *owner);
bool space_setup_ensure_account(DWORD lookup, bool enabled, wchar_t *password, SpaceAddUser add_user);
bool space_setup_grant_access(HANDLE folder, const SpaceSid *owner, const SpaceSid *account);
bool space_provision_workspace(const SpaceSid *owner, wchar_t *password);

#endif
