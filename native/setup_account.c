#include "setup_account.h"
#include "manager_task.h"

#include <aclapi.h>
#include <wchar.h>

static const wchar_t workspace_name[] = L"RobloxSpaceBeta";

static DWORD user_enabled(const wchar_t *name, bool *enabled)
{
    USER_INFO_1 *info = NULL;
    const DWORD result = NetUserGetInfo(NULL, name, 1, (LPBYTE *)&info);
    *enabled = result == NERR_Success && !(info->usri1_flags & UF_ACCOUNTDISABLE);
    if (info) NetApiBufferFree(info);
    return result;
}

bool space_account_enabled(void)
{
    bool enabled;
    return user_enabled(workspace_name, &enabled) == NERR_Success && enabled;
}

static bool identify(PSID sid, wchar_t name[257], wchar_t domain[257], SID_NAME_USE *kind)
{
    DWORD n = 257, d = 257;
    return LookupAccountSidW(NULL, sid, name, &n, domain, &d, kind);
}

static bool builtin(WELL_KNOWN_SID_TYPE type, SpaceSid *sid)
{
    DWORD size = sizeof(sid->bytes);
    return CreateWellKnownSid(type, NULL, sid->bytes, &size);
}

bool space_setup_owner(DWORD pid, SpaceTime started, SpaceSid *owner)
{
    DWORD caller, current;
    if (!space_is_elevated() || !ProcessIdToSessionId(pid, &caller) || !caller ||
        !ProcessIdToSessionId(GetCurrentProcessId(), &current) || caller != current)
        return false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!process) return false;
    SpacePath running, executable;
    const bool matched = WaitForSingleObject(process, 0) == WAIT_TIMEOUT &&
        space_process_start(pid) == started && space_process_image(process, &running) &&
        space_module_path(&executable) && space_wide_equal(executable.text, running.text) &&
        space_process_sid(process, owner);
    CloseHandle(process);
    if (!matched) return false;
    wchar_t user[257], domain[257], local[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD length = sizeof(local) / sizeof(local[0]);
    SID_NAME_USE kind;
    bool enabled;
    return identify(owner->bytes, user, domain, &kind) && kind == SidTypeUser &&
        GetComputerNameW(local, &length) && space_wide_equal(local, domain) &&
        !space_wide_equal(user, workspace_name) && user_enabled(user, &enabled) == NERR_Success && enabled;
}

static bool standard_user(const SpaceSid *account)
{
    SpaceSid admin, users;
    wchar_t group[257], domain[257];
    SID_NAME_USE kind;
    if (!builtin(WinBuiltinAdministratorsSid, &admin) || !identify(admin.bytes, group, domain, &kind)) return false;
    LOCALGROUP_USERS_INFO_0 *memberships = NULL;
    DWORD count, total;
    if (NetUserGetLocalGroups(NULL, workspace_name, 0, LG_INCLUDE_INDIRECT,
        (LPBYTE *)&memberships, MAX_PREFERRED_LENGTH, &count, &total) != NERR_Success) {
        if (memberships) NetApiBufferFree(memberships);
        return false;
    }
    bool ok = true;
    for (DWORD i = 0; i < count; ++i)
        if (space_wide_equal(memberships[i].lgrui0_name, group)) { ok = false; break; }
    NetApiBufferFree(memberships);
    if (!ok || !builtin(WinBuiltinUsersSid, &users) || !identify(users.bytes, group, domain, &kind)) return false;
    LOCALGROUP_MEMBERS_INFO_0 membership = { (PSID)account->bytes };
    const DWORD result = NetLocalGroupAddMembers(NULL, group, 0, (LPBYTE)&membership, 1);
    return result == NERR_Success || result == ERROR_MEMBER_IN_ALIAS;
}

bool space_setup_ensure_account(DWORD lookup, bool enabled, wchar_t *password, SpaceAddUser add_user)
{
    if (lookup != NERR_UserNotFound)
        return lookup == NERR_Success && enabled;
    if (!*password) return false;
    USER_INFO_1 user = { .usri1_name = (wchar_t *)workspace_name, .usri1_password = password,
        .usri1_priv = USER_PRIV_USER, .usri1_comment = L"Roblox isolated workspace",
        .usri1_flags = UF_SCRIPT | UF_NORMAL_ACCOUNT };
    return add_user(NULL, 1, (LPBYTE)&user, NULL) == NERR_Success;
}

bool space_setup_grant_access(HANDLE folder, const SpaceSid *owner, const SpaceSid *account)
{
    SpaceSid system, admin;
    if (!builtin(WinLocalSystemSid, &system) || !builtin(WinBuiltinAdministratorsSid, &admin)) return false;
    PACL current = NULL, updated = NULL;
    PSECURITY_DESCRIPTOR descriptor = NULL;
    if (GetSecurityInfo(folder, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
        NULL, NULL, &current, NULL, &descriptor) != ERROR_SUCCESS) return false;
    const SpaceSid *identities[] = {owner, account, &system, &admin};
    EXPLICIT_ACCESSW access[4] = {0};
    for (size_t i = 0; i < 4; ++i) {
        access[i].grfAccessPermissions = i < 2 ?
            FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_GENERIC_EXECUTE | DELETE : FILE_ALL_ACCESS;
        access[i].grfAccessMode = SET_ACCESS;
        access[i].grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
        BuildTrusteeWithSidW(&access[i].Trustee, (PSID)identities[i]->bytes);
    }
    const bool ok = SetEntriesInAclW(4, access, current, &updated) == ERROR_SUCCESS &&
        SetSecurityInfo(folder, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
            NULL, NULL, updated, NULL) == ERROR_SUCCESS;
    if (updated) LocalFree(updated);
    if (descriptor) LocalFree(descriptor);
    return ok;
}

static bool found_worker(void *context, DWORD pid)
{
    (void)pid;
    *(bool *)context = true;
    return false;
}

bool space_provision_workspace(const SpaceSid *owner, wchar_t *password)
{
    if (!space_is_elevated() || !IsValidSid((PSID)owner->bytes)) return false;
    HANDLE mutex = CreateMutexW(NULL, FALSE, L"Global\\RobloxSpaceDuoLifecycle");
    if (!mutex) return false;
    const DWORD wait = WaitForSingleObject(mutex, 0);
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) {
        CloseHandle(mutex);
        return false;
    }
    bool worker_running = false, ok = false;
    SpacePath source, shared, worker;
    HANDLE folder = INVALID_HANDLE_VALUE;
    SpaceSid account;
    if (!space_module_path(&source) || !space_path_parent(&source) ||
        !space_path_join(&source, source.text, L"RobloxSpaceWorker.exe") ||
        GetFileAttributesW(source.text) == INVALID_FILE_ATTRIBUTES ||
        !space_each_process(L"RobloxSpaceWorker.exe", NULL, found_worker, &worker_running) || worker_running)
        goto finish;
    bool enabled;
    const DWORD result = user_enabled(workspace_name, &enabled);
    if (!space_setup_ensure_account(result, enabled, password, NetUserAdd) ||
        !space_account_sid(&account) || EqualSid((PSID)owner->bytes, account.bytes) ||
        !standard_user(&account) || !space_known_folder(&shared, &FOLDERID_ProgramData) ||
        !space_path_join(&shared, shared.text, L"RobloxSpace") ||
        (!CreateDirectoryW(shared.text, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) ||
        !space_path_join(&worker, shared.text, L"RobloxSpaceWorker.exe"))
        goto finish;
    folder = CreateFileW(shared.text, READ_CONTROL | WRITE_DAC | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    BY_HANDLE_FILE_INFORMATION info;
    ok = folder != INVALID_HANDLE_VALUE && GetFileInformationByHandle(folder, &info) &&
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
        space_task_configure(worker.text, &account) && space_setup_grant_access(folder, owner, &account) &&
        space_install_worker(source.text, worker.text);
finish:
    if (folder != INVALID_HANDLE_VALUE) CloseHandle(folder);
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return ok;
}
