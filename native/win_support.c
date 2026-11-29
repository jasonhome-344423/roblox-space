#define COBJMACROS
#include "win_support.h"

#include <tlhelp32.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

bool space_path_join(SpacePath *out, const wchar_t *directory, const wchar_t *leaf)
{
    const size_t base_length = wcslen(directory);
    const size_t leaf_length = wcslen(leaf);
    const bool slash = base_length && leaf_length && directory[base_length - 1] != L'\\' &&
        directory[base_length - 1] != L'/';
    if (base_length >= SPACE_PATH_CAPACITY || leaf_length >= SPACE_PATH_CAPACITY ||
        base_length + slash + leaf_length >= SPACE_PATH_CAPACITY) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return false;
    }
    wmemmove(out->text, directory, base_length);
    if (slash)
        out->text[base_length] = L'\\';
    wmemmove(out->text + base_length + slash, leaf, leaf_length + 1);
    return true;
}

const wchar_t *space_path_name(const wchar_t *path)
{
    const wchar_t *name = path;
    for (const wchar_t *p = path; *p; ++p)
        if (*p == L'\\' || *p == L'/')
            name = p + 1;
    return name;
}

bool space_path_parent(SpacePath *path)
{
    const wchar_t *name = space_path_name(path->text);
    if (name == path->text || !*name)
        return false;
    size_t length = (size_t)(name - path->text);
    if (!(length == 3 && path->text[1] == L':') && length != 1)
        --length;
    path->text[length] = L'\0';
    return true;
}

bool space_module_path(SpacePath *out)
{
    const DWORD length = GetModuleFileNameW(NULL, out->text, SPACE_PATH_CAPACITY);
    return length > 0 && length < SPACE_PATH_CAPACITY;
}

bool space_known_folder(SpacePath *out, const KNOWNFOLDERID *id)
{
    wchar_t *path = NULL;
    const HRESULT result = SHGetKnownFolderPath(id, 0, NULL, &path);
    if (FAILED(result)) {
        CoTaskMemFree(path);
        SetLastError((DWORD)result);
        return false;
    }
    const bool copied = space_path_join(out, path, L"");
    CoTaskMemFree(path);
    return copied;
}

bool space_wide_equal(const wchar_t *a, const wchar_t *b)
{
    return CompareStringOrdinal(a, -1, b, -1, TRUE) == CSTR_EQUAL;
}

SpaceTime space_filetime(FILETIME time)
{
    return ((SpaceTime)time.dwHighDateTime << 32) | time.dwLowDateTime;
}

SpaceTime space_utc_now(void)
{
    FILETIME time;
    GetSystemTimePreciseAsFileTime(&time);
    return space_filetime(time);
}

bool space_new_id(char out[SPACE_ID_CAPACITY])
{
    GUID id;
    wchar_t text[39];
    const HRESULT result = CoCreateGuid(&id);
    if (FAILED(result)) {
        SetLastError((DWORD)result);
        return false;
    }
    if (StringFromGUID2(&id, text, 39) != 39) {
        SetLastError(ERROR_INVALID_DATA);
        return false;
    }
    for (size_t i = 0; i < SPACE_ID_CAPACITY - 1; ++i) {
        const wchar_t ch = text[i + 1];
        out[i] = (char)(ch >= L'A' && ch <= L'F' ? ch + L'a' - L'A' : ch);
    }
    out[SPACE_ID_CAPACITY - 1] = '\0';
    return true;
}

bool space_valid_id(const char *text)
{
    if (strlen(text) != SPACE_ID_CAPACITY - 1 || !strcmp(text, "00000000-0000-0000-0000-000000000000"))
        return false;
    for (size_t i = 0; i < SPACE_ID_CAPACITY - 1; ++i) {
        const char ch = text[i];
        const bool hyphen = i == 8 || i == 13 || i == 18 || i == 23;
        const bool hex_digit = (ch >= '0' && ch <= '9') ||
            (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
        if (hyphen ? ch != '-' : !hex_digit)
            return false;
    }
    return true;
}

void space_bytes_free(SpaceBytes *bytes)
{
    free(bytes->data);
    *bytes = (SpaceBytes){0};
}

bool space_read_bytes(const wchar_t *path, size_t limit, SpaceBytes *out)
{
    *out = (SpaceBytes){0};
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE |
        FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD error = ERROR_SUCCESS;
    char *data = NULL;
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(file, &info)) {
        error = GetLastError();
        goto finish;
    }
    if (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) {
        error = ERROR_INVALID_DATA;
        goto finish;
    }
    if (info.nFileSizeHigh || info.nFileSizeLow > limit || info.nFileSizeLow == SIZE_MAX) {
        error = ERROR_FILE_TOO_LARGE;
        goto finish;
    }
    data = malloc((size_t)info.nFileSizeLow + 1);
    if (!data) {
        error = ERROR_OUTOFMEMORY;
        goto finish;
    }
    DWORD read = 0;
    if (!ReadFile(file, data, info.nFileSizeLow, &read, NULL)) {
        error = GetLastError();
        goto finish;
    }
    if (read != info.nFileSizeLow) {
        error = ERROR_HANDLE_EOF;
        goto finish;
    }
    data[read] = '\0';
    *out = (SpaceBytes){ data, read };
    data = NULL;
finish:
    free(data);
    CloseHandle(file);
    SetLastError(error);
    return !error;
}

bool space_read_state(const wchar_t *path, size_t limit, SpaceBytes *out)
{
    if (!space_read_bytes(path, limit, out))
        return false;
    if (memchr(out->data, '\0', out->size)) {
        space_bytes_free(out);
        SetLastError(ERROR_INVALID_DATA);
        return false;
    }
    if (out->size >= 3 && !memcmp(out->data, "\xef\xbb\xbf", 3)) {
        out->size -= 3;
        memmove(out->data, out->data + 3, out->size + 1);
    }
    return true;
}

bool space_publish(const wchar_t *path, const void *data, size_t size)
{
    if (size > MAXDWORD) {
        SetLastError(ERROR_FILE_TOO_LARGE);
        return false;
    }
    SpacePath temp;
    char id[SPACE_ID_CAPACITY];
    if (!space_new_id(id))
        return false;
    const int length = swprintf(temp.text, SPACE_PATH_CAPACITY, L"%ls.native-%hs", path, id);
    if (length < 0) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return false;
    }
    HANDLE file = CreateFileW(temp.text, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD written;
    DWORD error = ERROR_SUCCESS;
    if (!WriteFile(file, data, (DWORD)size, &written, NULL))
        error = GetLastError();
    else if (written != size)
        error = ERROR_WRITE_FAULT;
    else if (!FlushFileBuffers(file))
        error = GetLastError();
    CloseHandle(file);
    if (!error) {
        for (unsigned retry = 0; retry < 5; ++retry) {
            if (MoveFileExW(temp.text, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                return true;
            error = GetLastError();
            if (error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED)
                break;
            Sleep(10);
        }
    }
    DeleteFileW(temp.text);
    SetLastError(error);
    return false;
}

bool space_workspace_session(void)
{
    wchar_t user[257];
    DWORD length = sizeof(user) / sizeof(user[0]);
    DWORD session;
    const DWORD console = WTSGetActiveConsoleSessionId();
    return ProcessIdToSessionId(GetCurrentProcessId(), &session) && session &&
        console != MAXDWORD && session != console && GetUserNameW(user, &length) &&
        space_wide_equal(user, L"RobloxSpaceBeta");
}

SpaceTime space_process_start(DWORD pid)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return 0;
    FILETIME created, exited, kernel, user;
    const bool valid = GetProcessTimes(process, &created, &exited, &kernel, &user);
    CloseHandle(process);
    return valid ? space_filetime(created) : 0;
}

bool space_each_process(const wchar_t *image, const DWORD *session, SpaceProcessVisitor visit, void *context)
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return false;
    PROCESSENTRY32W entry = { .dwSize = sizeof(entry) };
    DWORD status = ERROR_SUCCESS;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            DWORD current;
            if (image && !space_wide_equal(entry.szExeFile, image))
                continue;
            if (session && (!ProcessIdToSessionId(entry.th32ProcessID, &current) || current != *session))
                continue;
            if (!visit(context, entry.th32ProcessID))
                goto finish;
        } while (Process32NextW(snapshot, &entry));
    }
    status = GetLastError();
    if (status == ERROR_NO_MORE_FILES)
        status = ERROR_SUCCESS;
finish:
    CloseHandle(snapshot);
    SetLastError(status);
    return !status;
}

typedef struct {
    DWORD pid;
    HWND window;
} WindowSearch;

static BOOL CALLBACK find_main_window(HWND window, LPARAM data)
{
    WindowSearch *search = (WindowSearch *)data;
    DWORD pid;
    GetWindowThreadProcessId(window, &pid);
    if (pid != search->pid || !IsWindowVisible(window) || GetWindow(window, GW_OWNER))
        return TRUE;
    search->window = window;
    return FALSE;
}

HWND space_main_window(DWORD pid)
{
    WindowSearch search = { .pid = pid };
    EnumWindows(find_main_window, (LPARAM)&search);
    return search.window;
}
