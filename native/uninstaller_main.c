#include "install_windows.h"
#include "app_log.h"

#include <roapi.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static bool maintenance(SpacePath *folder)
{
    const DWORD size = GetTempPathW(SPACE_PATH_CAPACITY, folder->text);
    return size && size < SPACE_PATH_CAPACITY &&
        space_path_join(folder, folder->text, L"RobloxSpaceMaintenance");
}

static bool finalize(void *context, const wchar_t *path)
{
    return *(const bool *)context || space_install_unregister(path);
}

static void cleanup_warning(const char *message, DWORD error)
{
    SpacePath folder, path;
    if (space_known_folder(&folder, &FOLDERID_LocalAppData) &&
        space_path_join(&folder, folder.text, L"RobloxSpace") &&
        space_path_join(&path, folder.text, L"uninstall-cleanup.log") && space_plain_path(path.text)) {
        char entry[128];
        snprintf(entry, sizeof(entry), "%s (error=%lu)", message, error);
        SpaceLog log = {.path = path.text, .component = "uninstaller"};
        space_log_write(&log, entry);
    }
}

static bool start_maintenance(const wchar_t *image, const wchar_t *target, const wchar_t *operation,
    bool english, bool silent, bool portable);

/* Windows allows a running image to be renamed, even though it cannot yet be
   deleted. Keeping it beside the install directory permits a same-volume move. */
static bool uninstall_silent(const wchar_t *self, const wchar_t *root, bool portable)
{
    SpacePath parent, running;
    char id[SPACE_ID_CAPACITY];
    BYTE digest[32];
    DWORD size;
    if (!space_path_join(&parent, root, L"") || !space_path_parent(&parent) || !space_new_id(id) ||
        !space_sha256_file(self, digest, &size) ||
        swprintf(running.text, SPACE_PATH_CAPACITY, L"%ls%ls.space-uninstall-%hs.exe", parent.text,
            parent.text[wcslen(parent.text) - 1] == L'\\' ? L"" : L"\\", id) < 0 ||
        !MoveFileExW(self, running.text, MOVEFILE_WRITE_THROUGH))
        return false;
    if (!CopyFileW(running.text, self, TRUE)) {
        MoveFileExW(running.text, self, MOVEFILE_WRITE_THROUGH);
        return false;
    }
    if (!space_uninstall_files(root, self, finalize, &portable)) {
        if (space_unlink_verified(self, digest, size))
            MoveFileExW(running.text, self, MOVEFILE_WRITE_THROUGH);
        return false;
    }
    if (!start_maintenance(running.text, running.text, L"--remove-retired", true, true, portable) &&
        !MoveFileExW(running.text, NULL, MOVEFILE_DELAY_UNTIL_REBOOT))
        cleanup_warning("Uninstall completed but retired executable cleanup could not be scheduled", GetLastError());
    return true;
}

static bool retired_filename(const wchar_t *file)
{
    const wchar_t prefix[] = L".space-uninstall-";
    const wchar_t *name = space_path_name(file);
    const size_t offset = sizeof(prefix) / sizeof(prefix[0]) - 1;
    if (wcsncmp(name, prefix, offset) || wcslen(name + offset) != SPACE_ID_CAPACITY - 1 + 4 ||
        wcscmp(name + offset + SPACE_ID_CAPACITY - 1, L".exe"))
        return false;
    char id[SPACE_ID_CAPACITY] = {0};
    for (size_t i = 0; i < sizeof(id) - 1; ++i) {
        if (name[offset + i] > 127) return false;
        id[i] = (char)name[offset + i];
    }
    return space_valid_id(id);
}

static bool finish_uninstall(const wchar_t *file, const wchar_t *handle_text, bool portable, bool remove_retired)
{
    SpacePath image, directory, path;
    wchar_t *end;
    const uintptr_t parsed = (uintptr_t)wcstoull(handle_text, &end, 10);
    if (!parsed || *end || !space_module_path(&image) || !maintenance(&directory) ||
        !space_path_join(&path, image.text, L"") || !space_path_parent(&path) ||
        !space_wide_equal(directory.text, path.text) ||
        !(remove_retired ? retired_filename(file) : space_wide_equal(space_path_name(file), L"Uninstall.exe")))
        return false;
    HANDLE owner = (HANDLE)parsed;
    const DWORD pid = GetProcessId(owner);
    const bool done = pid && pid != GetCurrentProcessId() && WaitForSingleObject(owner, 30000) == WAIT_OBJECT_0;
    CloseHandle(owner);
    if (!done || !space_path_join(&path, file, L"") || !space_path_parent(&path)) return false;
    BYTE a[32], b[32];
    DWORD length_a, length_b;
    if (remove_retired) {
        const bool removed = space_sha256_file(image.text, a, &length_a) && space_unlink_verified(file, a, length_a);
        if (!removed)
            cleanup_warning("Uninstall completed but the retired executable could not be removed", GetLastError());
        return removed;
    }
    HANDLE lock = space_install_lock();
    if (!lock) return false;
    const bool ok = space_sha256_file(image.text, a, &length_a) && space_sha256_file(file, b, &length_b) &&
        length_a == length_b && !memcmp(a, b, sizeof(a)) &&
        (portable || space_install_stopped(path.text)) && space_uninstall_files(path.text, file, finalize, &portable);
    CloseHandle(lock);
    return ok;
}

static bool start_maintenance(const wchar_t *image, const wchar_t *target, const wchar_t *operation,
    bool english, bool silent, bool portable)
{
    SpacePath directory, helper, line = {0};
    char id[SPACE_ID_CAPACITY];
    if (!maintenance(&directory) || !space_create_directories(directory.text) || !space_new_id(id) ||
        swprintf(helper.text, SPACE_PATH_CAPACITY, L"%ls\\%hs.exe", directory.text, id) < 0 ||
        !CopyFileW(image, helper.text, TRUE))
        return false;
    HANDLE owner = NULL;
    SIZE_T size = 0;
    LPPROC_THREAD_ATTRIBUTE_LIST attributes = NULL;
    bool initialized = false, started = false;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(), GetCurrentProcess(), &owner,
        SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, TRUE, 0)) goto finish;
    InitializeProcThreadAttributeList(NULL, 1, 0, &size);
    if (!size || !(attributes = malloc(size)) || !InitializeProcThreadAttributeList(attributes, 1, 0, &size)) goto finish;
    initialized = true;
    wchar_t handle[32];
    swprintf(handle, 32, L"%llu", (unsigned long long)(uintptr_t)owner);
    if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &owner, sizeof(owner), NULL, NULL) ||
        !space_quote_append(line.text, SPACE_PATH_CAPACITY, helper.text) ||
        !space_quote_append(line.text, SPACE_PATH_CAPACITY, operation) ||
        !space_quote_append(line.text, SPACE_PATH_CAPACITY, target) ||
        !space_quote_append(line.text, SPACE_PATH_CAPACITY, handle) ||
        !space_quote_append(line.text, SPACE_PATH_CAPACITY, english ? L"en" : L"zh-Hans") ||
        !space_quote_append(line.text, SPACE_PATH_CAPACITY, silent ? L"silent" : L"interactive") ||
        !space_quote_append(line.text, SPACE_PATH_CAPACITY, portable ? L"portable" : L"installed")) goto finish;
    STARTUPINFOEXW startup = { .StartupInfo = { .cb = sizeof(startup) }, .lpAttributeList = attributes };
    PROCESS_INFORMATION process;
    started = CreateProcessW(helper.text, line.text, NULL, NULL, TRUE, EXTENDED_STARTUPINFO_PRESENT,
        NULL, directory.text, &startup.StartupInfo, &process);
    if (started) {
        if (!MoveFileExW(helper.text, NULL, MOVEFILE_DELAY_UNTIL_REBOOT))
            cleanup_warning("Temporary uninstall helper cleanup could not be scheduled", GetLastError());
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
finish:
    if (initialized) DeleteProcThreadAttributeList(attributes);
    free(attributes);
    if (owner) CloseHandle(owner);
    if (!started) DeleteFileW(helper.text);
    return started;
}

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE previous, _In_ PWSTR ignored, _In_ int show)
{
    (void)instance; (void)previous; (void)ignored; (void)show;
    int count;
    wchar_t **args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!args) return ERROR_INVALID_PARAMETER;
    const bool remove_retired = count == 7 && !wcscmp(args[1], L"--remove-retired");
    const bool finish = remove_retired || (count == 7 && !wcscmp(args[1], L"--finish"));
    bool english = space_installer_english(), silent = false, portable = false, valid = true;
    if (finish) {
        english = !wcscmp(args[4], L"en");
        silent = !wcscmp(args[5], L"silent");
        portable = !wcscmp(args[6], L"portable");
    } else for (int i = 1; valid && i < count; ++i) {
        if (!wcscmp(args[i],L"/VERYSILENT") || !wcscmp(args[i],L"/SILENT")) silent = true;
        else if (!wcscmp(args[i],L"/PORTABLE")) portable = true;
        else if (!wcscmp(args[i],L"/LANG=en")) english = true;
        else if (!wcscmp(args[i],L"/LANG=zh-Hans")) english = false;
        else if (!wcscmp(args[i],L"/NORESTART")) {}
        else valid = false;
    }
    if (!valid || FAILED(RoInitialize(RO_INIT_SINGLETHREADED))) { LocalFree(args); return ERROR_INVALID_PARAMETER; }
    const wchar_t *title = english ? L"Uninstall Roblox Space" : L"卸载 Roblox 空间";
    bool ok = false;
    if (finish) {
        ok = finish_uninstall(args[2], args[3], portable, remove_retired);
        if (ok && !silent) MessageBoxW(NULL, english ? L"Roblox Space has been uninstalled." : L"Roblox 空间已卸载。",
            title, MB_OK | MB_ICONINFORMATION);
    } else if (!silent && MessageBoxW(NULL, english ?
        L"Uninstall Roblox Space? Pairing, phone alerts, and Duo will be kept." :
        L"卸载 Roblox 空间？配对、手机通知设置和 Duo 会保留。", title, MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION) != IDYES) {
        LocalFree(args);
        RoUninitialize();
        return ERROR_CANCELLED;
    } else {
        SpacePath self, root, normalized;
        SpacePackage files = {0};
        HANDLE lock = space_install_lock();
        if (lock && space_module_path(&self) && space_wide_equal(space_path_name(self.text), L"Uninstall.exe") &&
            space_path_join(&root, self.text, L"") && space_path_parent(&root) && space_install_directory(root.text, &normalized) &&
            (portable || space_install_stopped(root.text)) && space_install_record(root.text, &files))
            ok = silent ? uninstall_silent(self.text, root.text, portable) :
                start_maintenance(self.text, self.text, L"--finish", english, false, portable);
        space_package_free(&files);
        if (lock) CloseHandle(lock);
    }
    if (!ok && !silent) MessageBoxW(NULL, english ? L"Uninstall failed. Close Roblox Space and try again." :
        L"无法卸载。请关闭 Roblox 空间后重试。", title, MB_OK | MB_ICONERROR);
    LocalFree(args);
    RoUninitialize();
    return ok ? 0 : ERROR_GEN_FAILURE;
}
