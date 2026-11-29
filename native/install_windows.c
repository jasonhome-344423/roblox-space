#define COBJMACROS
#include "install_windows.h"
#include "build_identity.h"
#include "manager_platform.h"
#include "viewer.h"

#include <shobjidl.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static const wchar_t key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\RobloxSpace-50C74DBA-AE15-4DBC-B8CD-9679DAC4E2F7";

bool space_supported_windows(void)
{
    wchar_t build[32];
    DWORD size = sizeof(build);
    return RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
        L"CurrentBuildNumber", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, NULL, build, &size) == ERROR_SUCCESS &&
        wcstol(build, NULL, 10) >= 26100;
}

bool space_installer_english(void)
{
    SpacePath state;
    SpaceBytes bytes;
    if (!space_known_folder(&state, &FOLDERID_LocalAppData) ||
        !space_path_join(&state, state.text, L"RobloxSpace\\ui-language.txt") ||
        !space_read_state(state.text, 64, &bytes))
        return false;
    while (bytes.size && (bytes.data[bytes.size - 1] == '\n' || bytes.data[bytes.size - 1] == '\r'))
        bytes.data[--bytes.size] = '\0';
    const bool english = !strcmp(bytes.data, "en");
    space_bytes_free(&bytes);
    return english;
}

static bool install_location(SpacePath *out)
{
    DWORD size = sizeof(out->text);
    out->text[0] = L'\0';
    const LSTATUS result = RegGetValueW(HKEY_CURRENT_USER, key, L"InstallLocation", RRF_RT_REG_SZ, NULL, out->text, &size);
    return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND || result == ERROR_PATH_NOT_FOUND;
}

bool space_default_install(SpacePath *out)
{
    SpacePath registered;
    if (!install_location(&registered)) return false;
    return registered.text[0] ? space_install_directory(registered.text, out) :
        space_known_folder(out, &FOLDERID_LocalAppData) && space_path_join(out, out->text, L"Programs\\RobloxSpace");
}

HANDLE space_install_lock(void)
{
    HANDLE mutex = CreateMutexW(NULL, FALSE, L"Local\\RobloxSpaceInstaller");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        return NULL;
    }
    return mutex;
}

typedef struct { const wchar_t *directory; bool active; } Running;

static bool running_file(void *context, DWORD pid)
{
    Running *search = context;
    if (pid == GetCurrentProcessId()) return true;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return true;
    SpacePath image;
    search->active = space_process_image(process, &image) && space_path_within(image.text, search->directory);
    CloseHandle(process);
    return !search->active;
}

bool space_install_stopped(const wchar_t *directory)
{
    HANDLE host = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\RobloxSpaceHostF6");
    if (host) { CloseHandle(host); return false; }
    if (GetLastError() == ERROR_ACCESS_DENIED) return false;
    Running state = { directory, false };
    static const wchar_t *const names[] = {L"RobloxSpace.exe", L"RobloxSpaceManager.exe", L"FirstSetup.exe", L"Moonlight.exe"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
        if (!space_each_process(names[i], NULL, running_file, &state) || state.active) return false;
    return true;
}

static bool value(HKEY handle, const wchar_t *name, const wchar_t *text)
{
    return RegSetValueExW(handle, name, 0, REG_SZ, (const BYTE *)text,
        (DWORD)((wcslen(text) + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

static bool link_path(size_t index, SpacePath *out)
{
    if (index == 0)
        return space_known_folder(out, &FOLDERID_Desktop) && space_path_join(out, out->text, L"Roblox Space.lnk");
    const wchar_t *name = index == 1 ? L"Roblox Space.lnk" :
        index == 2 ? L"First Setup - 首次配置.lnk" : L"Installation Guide - 安装必看.lnk";
    return space_known_folder(out, &FOLDERID_Programs) && space_path_join(out, out->text, L"Roblox Space") &&
        space_path_join(out, out->text, name);
}

static bool link_target(const wchar_t *link, SpacePath *target)
{
    IShellLinkW *item = NULL;
    IPersistFile *file = NULL;
    const bool ok = SUCCEEDED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
        &IID_IShellLinkW, (void **)&item)) &&
        SUCCEEDED(IShellLinkW_QueryInterface(item, &IID_IPersistFile, (void **)&file)) &&
        SUCCEEDED(IPersistFile_Load(file, link, STGM_READ)) &&
        SUCCEEDED(IShellLinkW_GetPath(item, target->text, SPACE_PATH_CAPACITY, NULL, SLGP_RAWPATH)) && target->text[0];
    if (file) IPersistFile_Release(file);
    if (item) IShellLinkW_Release(item);
    return ok;
}

static bool create_shortcut(const wchar_t *path, const wchar_t *target, const wchar_t *folder)
{
    SpacePath parent, current;
    if (!space_path_join(&parent, path, L"") || !space_path_parent(&parent) ||
        !space_create_directories(parent.text) || !space_plain_path(path))
        return false;
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES &&
        (!link_target(path, &current) || !space_path_within(current.text, folder))) return false;
    IShellLinkW *link = NULL;
    IPersistFile *file = NULL;
    const bool ok = SUCCEEDED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
        &IID_IShellLinkW, (void **)&link)) &&
        SUCCEEDED(IShellLinkW_SetPath(link, target)) && SUCCEEDED(IShellLinkW_SetWorkingDirectory(link, folder)) &&
        SUCCEEDED(IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&file)) &&
        SUCCEEDED(IPersistFile_Save(file, path, FALSE));
    if (file) IPersistFile_Release(file);
    if (link) IShellLinkW_Release(link);
    return ok;
}

typedef struct { SpacePath path; SpaceBytes prior; bool existed, changed; } Alias;

static bool register_windows(const wchar_t *directory, const wchar_t *icon, const wchar_t *uninstaller)
{
    static const wchar_t *const names[] = {L"DisplayName", L"Publisher", L"InstallLocation",
        L"DisplayIcon", L"UninstallString", L"QuietUninstallString", L"NoModify", L"NoRepair", L"DisplayVersion"};
    struct { DWORD type, length; BYTE bytes[2048]; bool present; } old[9] = {0};
    HKEY registered;
    DWORD disposition;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, key, 0, NULL, 0, KEY_QUERY_VALUE | KEY_SET_VALUE,
        NULL, &registered, &disposition) != ERROR_SUCCESS)
        return false;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        old[i].length = sizeof(old[i].bytes);
        const LSTATUS query = RegQueryValueExW(registered, names[i], NULL, &old[i].type, old[i].bytes, &old[i].length);
        old[i].present = query == ERROR_SUCCESS;
        if (!old[i].present && query != ERROR_FILE_NOT_FOUND) {
            RegCloseKey(registered);
            if (disposition == REG_CREATED_NEW_KEY) RegDeleteKeyW(HKEY_CURRENT_USER, key);
            return false;
        }
    }
    wchar_t normal[MAX_PATH + 2], quiet[MAX_PATH + 40];
    const DWORD yes = 1;
    const bool ok = swprintf(normal, sizeof(normal) / sizeof(normal[0]), L"\"%ls\"", uninstaller) > 0 &&
        swprintf(quiet, sizeof(quiet) / sizeof(quiet[0]), L"%ls /VERYSILENT /NORESTART", normal) > 0 &&
        value(registered, L"DisplayName", L"Roblox Space") && value(registered, L"Publisher", L"Roblox Space") &&
        value(registered, L"DisplayVersion", SPACE_PRODUCT_VERSION_W) &&
        value(registered, L"InstallLocation", directory) && value(registered, L"DisplayIcon", icon) &&
        value(registered, L"UninstallString", normal) && value(registered, L"QuietUninstallString", quiet) &&
        RegSetValueExW(registered, L"NoModify", 0, REG_DWORD, (const BYTE *)&yes, sizeof(yes)) == ERROR_SUCCESS &&
        RegSetValueExW(registered, L"NoRepair", 0, REG_DWORD, (const BYTE *)&yes, sizeof(yes)) == ERROR_SUCCESS;
    if (!ok && disposition == REG_OPENED_EXISTING_KEY) {
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
            if (old[i].present) RegSetValueExW(registered, names[i], 0, old[i].type, old[i].bytes, old[i].length);
            else RegDeleteValueW(registered, names[i]);
        }
    }
    RegCloseKey(registered);
    if (!ok && disposition == REG_CREATED_NEW_KEY) RegDeleteKeyW(HKEY_CURRENT_USER, key);
    return ok;
}

bool space_install_register(const wchar_t *directory, bool shortcuts)
{
    SpacePath previous, icon, uninstaller;
    if (!install_location(&previous) || (previous.text[0] && !space_wide_equal(previous.text, directory)) ||
        !space_path_join(&icon, directory, L"RobloxSpace.exe") ||
        !space_path_join(&uninstaller, directory, L"Uninstall.exe")) return false;
    if (!shortcuts) return register_windows(directory, icon.text, uninstaller.text);
    Alias *aliases = calloc(4, sizeof(*aliases));
    if (!aliases) return false;
    static const wchar_t *const targets[] = {L"RobloxSpace.exe", L"RobloxSpace.exe", L"FirstSetup.exe", SPACE_INSTALL_GUIDE};
    SpacePath target, old;
    bool ok = false;
    for (size_t i = 0; i < 4; ++i) {
        Alias *alias = aliases + i;
        if (!link_path(i, &alias->path) || !space_plain_path(alias->path.text)) goto finish;
        alias->existed = GetFileAttributesW(alias->path.text) != INVALID_FILE_ATTRIBUTES;
        if (alias->existed && (!link_target(alias->path.text, &old) || !space_path_within(old.text, directory) ||
            !space_read_bytes(alias->path.text, 128 * 1024, &alias->prior))) goto finish;
    }
    for (size_t i = 0; i < 4; ++i) {
        Alias *alias = aliases + i;
        if (!space_path_join(&target, directory, targets[i])) goto finish;
        alias->changed = true;
        if (!create_shortcut(alias->path.text, target.text, directory)) goto finish;
    }
    ok = register_windows(directory, icon.text, uninstaller.text);
finish:
    for (size_t i = 0; i < 4; ++i) {
        Alias *alias = aliases + i;
        if (!ok && alias->changed) {
            if (alias->existed) space_publish(alias->path.text, alias->prior.data, alias->prior.size);
            else DeleteFileW(alias->path.text);
        }
        space_bytes_free(&alias->prior);
    }
    free(aliases);
    return ok;
}

bool space_install_unregister(const wchar_t *directory)
{
    SpacePath alias, target;
    for (size_t i = 0; i < 4; ++i)
        if (link_path(i, &alias) && space_plain_path(alias.text) && link_target(alias.text, &target) &&
            space_path_within(target.text, directory) && !DeleteFileW(alias.text))
            return false;
    if (!install_location(&target)) return false;
    if (target.text[0] && space_wide_equal(target.text, directory)) {
        const LSTATUS result = RegDeleteKeyW(HKEY_CURRENT_USER, key);
        return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
    }
    return true;
}

static bool copy_if_missing(const wchar_t *source, const wchar_t *target, size_t limit)
{
    if (GetFileAttributesW(target) != INVALID_FILE_ATTRIBUTES) return space_plain_path(target);
    if (!space_plain_path(source) || !space_plain_path(target)) return false;
    SpaceBytes bytes;
    if (!space_read_state(source, limit, &bytes)) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
    }
    SpacePath parent;
    const bool ok = space_path_join(&parent, target, L"") && space_path_parent(&parent) &&
        space_create_directories(parent.text) &&
        (CopyFileW(source, target, TRUE) || GetLastError() == ERROR_FILE_EXISTS);
    space_bytes_free(&bytes);
    return ok;
}

bool space_migrate_settings(void)
{
    SpacePath local, old, current, from, to, recovery;
    if (!space_known_folder(&local, &FOLDERID_LocalAppData) ||
        !space_path_join(&old, local.text, L"RobloxSpaceBeta") || !space_path_join(&current, local.text, L"RobloxSpace"))
        return false;
    if (GetFileAttributesW(old.text) == INVALID_FILE_ATTRIBUTES) return true;
    if (!space_path_join(&to, current.text, L"mobile-settings.dat") ||
        !space_path_join(&recovery, current.text, L"mobile-settings.dat.settings-backup"))
        return false;
    if (GetFileAttributesW(to.text) == INVALID_FILE_ATTRIBUTES &&
        GetFileAttributesW(recovery.text) == INVALID_FILE_ATTRIBUTES) {
        if (!space_path_join(&from, old.text, L"mobile-settings.dat") || !copy_if_missing(from.text, to.text, 65536))
            return false;
        if (GetFileAttributesW(to.text) == INVALID_FILE_ATTRIBUTES &&
            (!space_path_join(&from, old.text, L"mobile-settings.dat.settings-backup") ||
            !copy_if_missing(from.text, recovery.text, 65536)))
            return false;
    }
    if (!space_path_join(&from, old.text, L"ViewerProfile\\Moonlight Game Streaming Project\\Moonlight.ini") ||
        !space_path_join(&to, current.text, L"PairedClient\\Moonlight Game Streaming Project\\Moonlight.ini") ||
        !copy_if_missing(from.text, to.text, 2 * 1024 * 1024))
        return false;
    if (GetFileAttributesW(to.text) != INVALID_FILE_ATTRIBUTES)
        return space_path_join(&from, current.text, L"PairedClient") && space_prepare_pairing(from.text);
    return true;
}

bool space_quote_append(wchar_t *line, size_t capacity, const wchar_t *argument)
{
    size_t used = wcslen(line);
    if (used + 3 >= capacity) return false;
    if (used) line[used++] = L' ';
    line[used++] = L'"';
    size_t slashes = 0;
    const wchar_t *p = argument;
    for (; *p; ++p) {
        if (*p == L'\\') { ++slashes; continue; }
        size_t count = *p == L'"' ? 2 * slashes + 1 : slashes;
        if (count >= capacity - used - 2) return false;
        while (count--) line[used++] = L'\\';
        line[used++] = *p;
        slashes = 0;
    }
    if (2 * slashes >= capacity - used - 1) return false;
    for (size_t i = 0; i < 2 * slashes; ++i) line[used++] = L'\\';
    line[used++] = L'"';
    line[used] = L'\0';
    return true;
}
