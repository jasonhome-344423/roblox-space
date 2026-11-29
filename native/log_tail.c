#include "log_tail.h"

#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { LOG_BLOCK = 65536, MAX_POLL = 2 * 1024 * 1024, ANCHOR_SIZE = 64 };

struct SpaceLogTail {
    SpacePath path;
    DWORD volume;
    uint64_t identity;
    uint64_t offset;
    unsigned char anchor[ANCHOR_SIZE];
    char partial[LOG_BLOCK];
    char buffer[LOG_BLOCK];
    char reverse_line[LOG_BLOCK];
    size_t partial_size;
    bool discard;
    bool require_baseline;
};

SpaceLogTail *space_log_tail_create(void)
{
    return calloc(1, sizeof(SpaceLogTail));
}

void space_log_tail_free(SpaceLogTail *tail)
{
    free(tail);
}

void space_log_read_free(SpaceLogRead *read)
{
    free(read->events);
    *read = (SpaceLogRead){0};
}

static size_t minimum(uint64_t a, size_t b)
{
    return a < b ? (size_t)a : b;
}

static bool read_at(HANDLE file, uint64_t offset, void *output, size_t bytes)
{
    if (!bytes)
        return true;
    LARGE_INTEGER where;
    where.QuadPart = (LONGLONG)offset;
    if (!SetFilePointerEx(file, where, NULL, FILE_BEGIN))
        return false;
    char *cursor = output;
    while (bytes) {
        DWORD read;
        if (!ReadFile(file, cursor, (DWORD)bytes, &read, NULL))
            return false;
        if (!read) {
            SetLastError(ERROR_HANDLE_EOF);
            return false;
        }
        cursor += read;
        bytes -= read;
    }
    return true;
}

static bool read_anchor(HANDLE file, uint64_t end, unsigned char anchor[ANCHOR_SIZE])
{
    const size_t count = minimum(end, ANCHOR_SIZE);
    memset(anchor, 0, ANCHOR_SIZE);
    return read_at(file, end - count, anchor, count);
}

static bool append_event(SpaceLogRead *out, SpaceLogEvent event)
{
    if (event.signal == SPACE_SIGNAL_NONE)
        return true;
    if (out->count == out->capacity) {
        const size_t next = out->capacity ? out->capacity * 2 : 16;
        SpaceLogEvent *events = realloc(out->events, sizeof(*events) * next);
        if (!events) {
            SetLastError(ERROR_OUTOFMEMORY);
            return false;
        }
        out->capacity = next;
        out->events = events;
    }
    out->events[out->count++] = event;
    return true;
}

static void forward_order(char *text, size_t size)
{
    for (size_t i = 0; i < size / 2; ++i) {
        const char ch = text[i];
        text[i] = text[size - i - 1];
        text[size - i - 1] = ch;
    }
}

static bool baseline_line(SpaceLogRead *out, char *line, size_t size, bool *last)
{
    forward_order(line, size);
    const SpaceLogEvent event = space_parse_log_line(line, size);
    *last = event.signal == SPACE_SIGNAL_JOINING;
    return (*last || out->count < 128) ? append_event(out, event) : true;
}

static bool scan_baseline(SpaceLogTail *tail, HANDLE file, uint64_t end, SpaceLogRead *out)
{
    size_t reverse_size = 0;
    bool trailing = true;
    bool discard_line = false;
    bool last = false;
    while (end && !last) {
        const size_t count = minimum(end, LOG_BLOCK);
        end -= count;
        if (!read_at(file, end, tail->buffer, count))
            return false;
        for (size_t i = count; i > 0; --i) {
            const char ch = tail->buffer[i - 1];
            if (ch != '\n') {
                if (!discard_line && reverse_size < LOG_BLOCK)
                    tail->reverse_line[reverse_size++] = ch;
                else {
                    reverse_size = 0;
                    discard_line = true;
                }
                continue;
            }
            if (trailing) {
                forward_order(tail->reverse_line, reverse_size);
                memcpy(tail->partial, tail->reverse_line, reverse_size);
                tail->partial_size = reverse_size;
                tail->discard = discard_line;
                trailing = false;
            } else if (!discard_line) {
                if (!baseline_line(out, tail->reverse_line, reverse_size, &last))
                    return false;
                if (last)
                    break;
            }
            reverse_size = 0;
            discard_line = false;
        }
    }
    if (trailing) {
        forward_order(tail->reverse_line, reverse_size);
        memcpy(tail->partial, tail->reverse_line, reverse_size);
        tail->partial_size = reverse_size;
        tail->discard = discard_line;
    } else if (!last && !discard_line && !baseline_line(out, tail->reverse_line, reverse_size, &last)) {
        return false;
    }
    for (size_t i = 0; i < out->count / 2; ++i) {
        const SpaceLogEvent event = out->events[i];
        out->events[i] = out->events[out->count - i - 1];
        out->events[out->count - i - 1] = event;
    }
    return true;
}

static bool scan_append(SpaceLogTail *tail, HANDLE file, uint64_t start, uint64_t end, SpaceLogRead *out)
{
    while (start < end) {
        const size_t count = minimum(end - start, LOG_BLOCK);
        if (!read_at(file, start, tail->buffer, count))
            return false;
        start += count;
        for (size_t i = 0; i < count; ++i) {
            const char ch = tail->buffer[i];
            if (ch == '\n') {
                if (!tail->discard &&
                    !append_event(out, space_parse_log_line(tail->partial, tail->partial_size)))
                    return false;
                tail->partial_size = 0;
                tail->discard = false;
            } else if (!tail->discard) {
                if (tail->partial_size < LOG_BLOCK)
                    tail->partial[tail->partial_size++] = ch;
                else {
                    tail->partial_size = 0;
                    tail->discard = true;
                }
            }
        }
    }
    return true;
}

bool space_log_tail_read(SpaceLogTail *tail, const wchar_t *path, bool force_baseline, SpaceLogRead *out)
{
    *out = (SpaceLogRead){0};
    if (!*path)
        return true;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    bool ok = false;
    BY_HANDLE_FILE_INFORMATION info;
    unsigned char anchor[ANCHOR_SIZE];
    if (!GetFileInformationByHandle(file, &info))
        goto finish;
    if (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) {
        SetLastError(ERROR_INVALID_DATA);
        goto finish;
    }
    const uint64_t identity = ((uint64_t)info.nFileIndexHigh << 32) | info.nFileIndexLow;
    const uint64_t length = ((uint64_t)info.nFileSizeHigh << 32) | info.nFileSizeLow;
    out->baseline = force_baseline || tail->require_baseline || !space_wide_equal(path, tail->path.text) ||
        tail->volume != info.dwVolumeSerialNumber || tail->identity != identity || length < tail->offset;
    tail->require_baseline = true;
    if (!out->baseline) {
        if (!read_anchor(file, tail->offset, anchor))
            goto finish;
        out->baseline = memcmp(anchor, tail->anchor, ANCHOR_SIZE) != 0;
    }
    const uint64_t end = out->baseline ? length : tail->offset + minimum(length - tail->offset, MAX_POLL);
    if (out->baseline) {
        if (!scan_baseline(tail, file, end, out))
            goto finish;
    } else if (!scan_append(tail, file, tail->offset, end, out)) {
        goto finish;
    }
    if (!read_anchor(file, end, tail->anchor) || !space_path_join(&tail->path, path, L""))
        goto finish;
    tail->volume = info.dwVolumeSerialNumber;
    tail->identity = identity;
    tail->offset = end;
    tail->require_baseline = false;
    ok = true;
finish:
    {
        const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
        CloseHandle(file);
        if (!ok)
            space_log_read_free(out);
        SetLastError(error);
    }
    return ok;
}

bool space_latest_player_log(const wchar_t *folder, SpaceTime process_start, SpacePath *out)
{
    SpacePath pattern;
    out->text[0] = L'\0';
    if (!space_path_join(&pattern, folder, L"*.log"))
        return false;
    WIN32_FIND_DATAW item;
    HANDLE search = FindFirstFileW(pattern.text, &item);
    if (search == INVALID_HANDLE_VALUE)
        return false;
    SpaceTime best_creation = 0, best_write = 0, best_difference = UINT64_MAX;
    do {
        if (item.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
            continue;
        wchar_t name[MAX_PATH];
        const size_t size = wcslen(item.cFileName);
        wmemcpy(name, item.cFileName, size + 1);
        CharLowerBuffW(name, (DWORD)size);
        if (size < 4 || wcscmp(name + size - 4, L".log") || !wcsstr(name, L"_player_") ||
            wcsstr(name, L"crashhandler"))
            continue;
        const SpaceTime created = space_filetime(item.ftCreationTime);
        const SpaceTime written = space_filetime(item.ftLastWriteTime);
        if (process_start) {
            if (created + 5 * SPACE_SECOND < process_start || created > process_start + 60 * SPACE_SECOND)
                continue;
            const SpaceTime difference = created >= process_start ? created - process_start : process_start - created;
            if (difference >= best_difference)
                continue;
            best_difference = difference;
        } else if (out->text[0] && (created < best_creation || (created == best_creation && written <= best_write))) {
            continue;
        }
        if (!space_path_join(out, folder, item.cFileName))
            break;
        best_creation = created;
        best_write = written;
    } while (FindNextFileW(search, &item));
    FindClose(search);
    return out->text[0] != L'\0';
}
