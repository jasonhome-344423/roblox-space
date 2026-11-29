#include "app_log.h"
#include "build_identity.h"

#include <stdio.h>

static HANDLE open_log(const wchar_t *path, DWORD disposition)
{
    return CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, disposition,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
}

void space_log_write(SpaceLog *log, const char *event)
{
    if (!log->path)
        return;
    HANDLE file = open_log(log->path, OPEN_ALWAYS);
    if (file == INVALID_HANDLE_VALUE)
        return;
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(file, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
        CloseHandle(file);
        return;
    }
    if (info.nFileSizeHigh || info.nFileSizeLow > 1024 * 1024) {
        CloseHandle(file);
        SpacePath archived;
        if (swprintf(archived.text, SPACE_PATH_CAPACITY, L"%ls.previous", log->path) < 0 ||
            !MoveFileExW(log->path, archived.text, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return;
        file = open_log(log->path, CREATE_NEW);
        if (file == INVALID_HANDLE_VALUE)
            return;
        log->initialized = false;
    }
    char at[SPACE_TIMESTAMP_CAPACITY], buffer[1600], clean[1201];
    size_t count = 0;
    while (count < sizeof(clean) - 1 && event[count]) {
        const char ch = event[count];
        clean[count++] = ch == '\n' || ch == '\r' ? ' ' : ch;
    }
    clean[count] = '\0';
    if (space_format_utc(space_utc_now(), false, at)) {
        const DWORD pid = GetCurrentProcessId();
        const char *component = log->component ? log->component : "host";
        const int size = log->initialized ?
            snprintf(buffer, sizeof(buffer), "%s %s pid=%lu %s\r\n", at, component, pid, clean) :
            snprintf(buffer, sizeof(buffer), "%s %s pid=%lu version=%s arch=%s build=%s source=%s builtUtc=%s\r\n%s %s pid=%lu %s\r\n",
                at, component, pid, SPACE_PRODUCT_VERSION, SPACE_ARCHITECTURE, SPACE_BUILD_ID, SPACE_BUILD_HASH,
                SPACE_BUILT_UTC, at, component, pid, clean);
        DWORD written;
        if (size > 0 && size < (int)sizeof(buffer) &&
            WriteFile(file, buffer, (DWORD)size, &written, NULL) && written == (DWORD)size)
            log->initialized = true;
    }
    CloseHandle(file);
}
