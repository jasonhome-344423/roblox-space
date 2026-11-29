#include "setup_account.h"

#include <aclapi.h>
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

static DWORD add_result;
static unsigned add_count;

static _Noreturn void fail(const char *description)
{
    fprintf(stderr, "%s (Windows error %lu)\n", description, GetLastError());
    exit(EXIT_FAILURE);
}

#define check(ok, description) do { if (!(ok)) fail(description); } while (0)

static NET_API_STATUS NET_API_FUNCTION add_user(LPCWSTR server, DWORD level, LPBYTE buffer, LPDWORD parameter)
{
    check(!server && level == 1 && buffer && !parameter, "create a local level-1 account");
    const USER_INFO_1 *user = (const USER_INFO_1 *)buffer;
    check(!wcscmp(user->usri1_name, L"RobloxSpaceBeta") && !wcscmp(user->usri1_password, L"fixture"),
        "pass the workspace name and supplied password");
    check(user->usri1_priv == USER_PRIV_USER && user->usri1_flags == (UF_SCRIPT | UF_NORMAL_ACCOUNT),
        "create an enabled standard account without administrative privileges");
    ++add_count;
    return add_result;
}

static bool allowed(PACL acl, PSID sid, DWORD mask, BYTE inherit)
{
    for (DWORD i = 0; i < acl->AceCount; ++i) {
        void *entry = NULL;
        if (!GetAce(acl, i, &entry) || !entry)
            return false;
        const ACCESS_ALLOWED_ACE *ace = entry;
        if (ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE && EqualSid((PSID)&ace->SidStart, sid) &&
            (ace->Mask & mask) == mask && (ace->Header.AceFlags & inherit) == inherit)
            return true;
    }
    return false;
}

static void test_acl(void)
{
    SpaceSid owner, account, other, system, administrators;
    DWORD size = sizeof(other.bytes);
    check(space_process_sid(GetCurrentProcess(), &owner), "read test caller SID");
    PSID fixture = NULL;
    check(ConvertStringSidToSidW(L"S-1-5-21-987654321-987654322-987654323-1234", &fixture) &&
        CopySid(sizeof(account.bytes), account.bytes, fixture), "create a fixture SID without adding a user");
    LocalFree(fixture);
    check(CreateWellKnownSid(WinLocalServiceSid, NULL, other.bytes, &size), "get an unrelated fixture SID");
    size = sizeof(system.bytes);
    check(CreateWellKnownSid(WinLocalSystemSid, NULL, system.bytes, &size), "get the system SID");
    size = sizeof(administrators.bytes);
    check(CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, administrators.bytes, &size), "get the administrators SID");

    wchar_t temp[MAX_PATH], path[MAX_PATH];
    const DWORD length = GetTempPathW(MAX_PATH, temp);
    check(length && length < MAX_PATH && GetTempFileNameW(temp, L"rba", 0, path) &&
        DeleteFileW(path) && CreateDirectoryW(path, NULL), "create a temporary ACL test directory");
    HANDLE folder = CreateFileW(path, READ_CONTROL | WRITE_DAC, FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    check(folder != INVALID_HANDLE_VALUE, "open only the temporary directory");
    PACL existing = NULL, seed = NULL;
    PSECURITY_DESCRIPTOR descriptor = NULL;
    check(GetSecurityInfo(folder, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &existing,
        NULL, &descriptor) == ERROR_SUCCESS, "read temporary DACL");
    EXPLICIT_ACCESSW access = { .grfAccessPermissions = FILE_GENERIC_READ, .grfAccessMode = GRANT_ACCESS };
    BuildTrusteeWithSidW(&access.Trustee, other.bytes);
    check(SetEntriesInAclW(1, &access, existing, &seed) == ERROR_SUCCESS &&
        SetSecurityInfo(folder, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, seed, NULL) == ERROR_SUCCESS,
        "add a pre-existing ACE to the temporary directory");
    LocalFree(seed);
    LocalFree(descriptor);

    check(space_setup_grant_access(folder, &owner, &account) && space_setup_grant_access(folder, &owner, &account),
        "apply the same workspace ACL twice");
    PACL acl = NULL;
    descriptor = NULL;
    check(GetSecurityInfo(folder, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &acl,
        NULL, &descriptor) == ERROR_SUCCESS && acl, "read resulting workspace DACL");
    const BYTE inherited = OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE;
    const DWORD workspace_rights = FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_GENERIC_EXECUTE | DELETE;
    check(allowed(acl, account.bytes, workspace_rights, inherited) && !allowed(acl, account.bytes, WRITE_DAC, 0),
        "workspace gets inheritable file access without ACL control");
    check(allowed(acl, owner.bytes, workspace_rights, inherited) &&
        allowed(acl, system.bytes, FILE_ALL_ACCESS, inherited) &&
        allowed(acl, administrators.bytes, FILE_ALL_ACCESS, inherited) &&
        allowed(acl, other.bytes, FILE_GENERIC_READ, 0), "preserve other access and grant required identities");
    LocalFree(descriptor);
    CloseHandle(folder);
    check(RemoveDirectoryW(path), "remove only the temporary ACL directory");
}

int main(void)
{
    wchar_t password[] = L"fixture", empty[] = L"";
    check(space_setup_ensure_account(NERR_Success, true, empty, add_user), "reuse an enabled account");
    check(!space_setup_ensure_account(NERR_Success, false, password, add_user), "reject a disabled account");
    check(!space_setup_ensure_account(ERROR_ACCESS_DENIED, true, password, add_user), "fail closed on an account query error");
    check(!space_setup_ensure_account(NERR_UserNotFound, false, empty, add_user) && add_count == 0,
        "never add a user when the password is missing");
    add_result = NERR_PasswordTooShort;
    check(!space_setup_ensure_account(NERR_UserNotFound, false, password, add_user) && add_count == 1,
        "propagate a failed user creation");
    add_result = NERR_Success;
    check(space_setup_ensure_account(NERR_UserNotFound, false, password, add_user) && add_count == 2,
        "create an account only when genuinely absent");
    test_acl();
    return EXIT_SUCCESS;
}
