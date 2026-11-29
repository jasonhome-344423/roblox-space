#include "viewer.h"

#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static const wchar_t settings[] = L"Moonlight Game Streaming Project\\Moonlight.ini";
static const wchar_t portable_marker[] = L"portable.dat";
static const size_t max_profile = 2 * 1024 * 1024;

typedef struct { const char *text; size_t length; } Line;

static Line next_line(const char **text)
{
    const char *newline = strchr(*text, '\n');
    const Line line = { *text, newline ? (size_t)(newline - *text) : strlen(*text) };
    *text = line.text + line.length + (newline != NULL);
    return line;
}

static Line trim(Line line)
{
    const char whitespace[] = " \t\r";
    while (line.length && strchr(whitespace, line.text[0])) {
        ++line.text;
        --line.length;
    }
    while (line.length && strchr(whitespace, line.text[line.length - 1]))
        --line.length;
    return line;
}

static bool equal_ascii(Line line, const char *value)
{
    const size_t length = strlen(value);
    if (length != line.length)
        return false;
    for (size_t i = 0; i < length; ++i) {
        char a = line.text[i], b = value[i];
        if (a >= 'A' && a <= 'Z') a += 'a' - 'A';
        if (b >= 'A' && b <= 'Z') b += 'a' - 'A';
        if (a != b) return false;
    }
    return true;
}

static bool section(Line line)
{
    return line.length > 1 && line.text[0] == '[' && line.text[line.length - 1] == ']';
}

static bool field(Line line, Line *key, Line *value)
{
    const char *split = memchr(line.text, '=', line.length);
    if (!split)
        return false;
    *key = trim((Line){ line.text, (size_t)(split - line.text) });
    *value = trim((Line){ split + 1, line.length - (size_t)(split - line.text) - 1 });
    return true;
}

enum {
    NAME = 1, CERT = 2, MANUAL_ADDRESS = 4, MANUAL_PORT = 8, LOCAL_ADDRESS = 16, LOCAL_PORT = 32
};

typedef struct { unsigned index, order, flag; bool enabled; } PairField;

static unsigned pair_flag(Line key)
{
    if (equal_ascii(key, "hostname")) return NAME;
    if (equal_ascii(key, "srvcert")) return CERT;
    if (equal_ascii(key, "manualaddress")) return MANUAL_ADDRESS;
    if (equal_ascii(key, "manualport")) return MANUAL_PORT;
    if (equal_ascii(key, "localaddress")) return LOCAL_ADDRESS;
    if (equal_ascii(key, "localport")) return LOCAL_PORT;
    return 0;
}

static unsigned pair_index(Line key)
{
    if (!key.length || key.length > 6)
        return 0;
    unsigned value = 1;
    for (size_t i = 0; i < key.length; ++i) {
        if (key.text[i] < '0' || key.text[i] > '9')
            return 0;
        value = value * 10 + (unsigned)(key.text[i] - '0');
    }
    return value;
}

static int compare_fields(const void *left, const void *right)
{
    const PairField *a = left, *b = right;
    if (a->index != b->index)
        return a->index < b->index ? -1 : 1;
    return a->order < b->order ? -1 : a->order > b->order;
}

static bool complete_pairing(unsigned flags)
{
    if ((flags & (NAME | CERT)) != (NAME | CERT))
        return false;
    return (flags & (MANUAL_ADDRESS | MANUAL_PORT)) == (MANUAL_ADDRESS | MANUAL_PORT) ||
        (flags & (LOCAL_ADDRESS | LOCAL_PORT)) == (LOCAL_ADDRESS | LOCAL_PORT);
}

bool space_paired_ini(const char *text)
{
    const size_t length = strlen(text);
    if (length > max_profile)
        return false;
    PairField *fields = NULL;
    size_t count = 0, capacity = 0;
    bool general = false, hosts = false, certificate = false, private_key = false, paired = false;
    while (*text) {
        const Line line = trim(next_line(&text));
        if (section(line)) {
            general = equal_ascii(line, "[General]");
            hosts = equal_ascii(line, "[hosts]");
            continue;
        }
        Line key, value;
        if ((!general && !hosts) || !field(line, &key, &value))
            continue;
        const bool populated = value.length && !equal_ascii(value, "@ByteArray()") && !equal_ascii(value, "\"\"");
        if (general) {
            if (equal_ascii(key, "certificate")) certificate = populated;
            if (equal_ascii(key, "key")) private_key = populated;
            continue;
        }
        const char *slash = memchr(key.text, '\\', key.length);
        if (!slash)
            continue;
        const size_t prefix = (size_t)(slash - key.text);
        const unsigned index = pair_index((Line){key.text, prefix});
        const unsigned flag = pair_flag((Line){slash + 1, key.length - prefix - 1});
        if (!index || !flag)
            continue;
        bool enabled;
        if (flag == NAME) enabled = equal_ascii(value, "RobloxBeta");
        else if (flag == CERT) enabled = populated;
        else if (flag == MANUAL_ADDRESS || flag == LOCAL_ADDRESS) enabled = equal_ascii(value, "127.0.0.1");
        else enabled = equal_ascii(value, "62461");
        if (count == capacity) {
            capacity = capacity ? capacity * 2 : 16;
            PairField *next = realloc(fields, capacity * sizeof(*fields));
            if (!next)
                goto finish;
            fields = next;
        }
        fields[count] = (PairField){index, (unsigned)count, flag, enabled};
        ++count;
    }
    if (certificate && private_key && count) {
        qsort(fields, count, sizeof(*fields), compare_fields);
        unsigned flags = 0, index = fields[0].index;
        for (size_t i = 0; i < count && !paired; ++i) {
            if (fields[i].index != index) {
                paired = complete_pairing(flags);
                flags = 0;
                index = fields[i].index;
            }
            if (fields[i].enabled) flags |= fields[i].flag;
            else flags &= ~fields[i].flag;
        }
        paired = paired || complete_pairing(flags);
    }
finish:
    free(fields);
    return paired;
}

bool space_viewer_clean_ini(const char *ini, SpaceBytes *out)
{
    *out = (SpaceBytes){0};
    const size_t input = strlen(ini);
    if (input > max_profile)
        return false;
    const char general_header[] = "[General]\r\n";
    const char setting[] = "confwarnings=false\r\n";
    char *text = malloc(input * 2 + sizeof(general_header) + sizeof(setting) + 5);
    if (!text)
        return false;
    size_t length = 0;
    bool general = false, written = false;
    while (*ini) {
        Line raw = next_line(&ini), key, value;
        if (raw.length && raw.text[raw.length - 1] == '\r')
            --raw.length;
        const Line line = trim(raw);
        const bool heading = section(line);
        if (heading)
            general = equal_ascii(line, "[General]");
        else if (general && field(line, &key, &value) && equal_ascii(key, "confwarnings"))
            continue;
        memcpy(text + length, raw.text, raw.length);
        length += raw.length;
        memcpy(text + length, "\r\n", 2);
        length += 2;
        if (heading && general && !written) {
            memcpy(text + length, setting, sizeof(setting) - 1);
            length += sizeof(setting) - 1;
            written = true;
        }
    }
    if (!written) {
        const size_t prefix = sizeof(general_header) + sizeof(setting) - 2;
        memmove(text + prefix, text, length);
        memcpy(text, general_header, sizeof(general_header) - 1);
        memcpy(text + sizeof(general_header) - 1, setting, sizeof(setting) - 1);
        length += prefix;
    }
    text[length] = '\0';
    *out = (SpaceBytes){ text, length };
    return true;
}

static bool local_path(const wchar_t *input, SpacePath *out)
{
    const DWORD length = GetFullPathNameW(input, SPACE_PATH_CAPACITY, out->text, NULL);
    if (length < 3 || length >= SPACE_PATH_CAPACITY || out->text[1] != L':' || out->text[2] != L'\\')
        return false;
    if (length > 3 && out->text[length - 1] == L'\\')
        out->text[length - 1] = L'\0';
    return true;
}

static bool directory_chain(SpacePath *path, bool create)
{
    for (wchar_t *p = path->text + 3; ; ++p) {
        if (*p != L'\\' && *p)
            continue;
        const wchar_t suffix = *p;
        *p = L'\0';
        DWORD attr = GetFileAttributesW(path->text);
        if (attr == INVALID_FILE_ATTRIBUTES && create && (CreateDirectoryW(path->text, NULL) ||
            GetLastError() == ERROR_ALREADY_EXISTS))
            attr = GetFileAttributesW(path->text);
        *p = suffix;
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY) ||
            (attr & FILE_ATTRIBUTE_REPARSE_POINT))
            return false;
        if (!suffix)
            return true;
    }
}

static bool profile_file(const wchar_t *profile, const wchar_t *name, bool create, SpacePath *out)
{
    SpacePath parent;
    return local_path(profile, &parent) && space_path_join(out, parent.text, name) &&
        space_path_join(&parent, out->text, L"") && space_path_parent(&parent) && directory_chain(&parent, create);
}

bool space_paired_profile(const wchar_t *profile)
{
    SpacePath path;
    SpaceBytes ini;
    if (!profile_file(profile, settings, false, &path) || !space_read_state(path.text, max_profile, &ini))
        return false;
    const bool paired = space_paired_ini(ini.data);
    space_bytes_free(&ini);
    return paired;
}

bool space_prepare_pairing(const wchar_t *profile)
{
    SpacePath marker;
    if (!profile_file(profile, portable_marker, true, &marker))
        return false;
    SpaceBytes bytes;
    if (space_read_state(marker.text, 128, &bytes)) {
        space_bytes_free(&bytes);
        return true;
    }
    if (GetLastError() != ERROR_FILE_NOT_FOUND)
        return false;
    HANDLE file = CreateFileW(marker.text, GENERIC_WRITE, 0, NULL, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    CloseHandle(file);
    return true;
}

bool space_prepare_viewer(const wchar_t *paired, const wchar_t *profile)
{
    SpacePath source, target;
    SpaceBytes ini = {0}, clean = {0}, marker = {0}, mappings = {0};
    bool ok = false;
    if (!profile_file(paired, settings, false, &source) || !profile_file(profile, settings, true, &target) ||
        space_wide_equal(source.text, target.text) || !space_read_state(source.text, max_profile, &ini) ||
        !ini.size || !space_viewer_clean_ini(ini.data, &clean) ||
        !profile_file(paired, portable_marker, false, &source) || !space_read_state(source.text, 128, &marker) ||
        !space_publish(target.text, clean.data, clean.size) ||
        !profile_file(profile, portable_marker, false, &target) || !space_publish(target.text, marker.data, marker.size))
        goto finish;
    const wchar_t database[] = L"cache\\gamecontrollerdb.txt";
    if (profile_file(paired, database, false, &source) && space_read_state(source.text, max_profile, &mappings) &&
        mappings.size) {
        if (!profile_file(profile, database, true, &target))
            goto finish;
        if (GetFileAttributesW(target.text) == INVALID_FILE_ATTRIBUTES &&
            !space_publish(target.text, mappings.data, mappings.size))
            goto finish;
    }
    ok = true;
finish:
    space_bytes_free(&ini);
    space_bytes_free(&clean);
    space_bytes_free(&marker);
    space_bytes_free(&mappings);
    return ok;
}

typedef struct { DWORD pid; HWND found; } StreamSearch;

static BOOL CALLBACK find_stream(HWND window, LPARAM parameter)
{
    StreamSearch *search = (StreamSearch *)parameter;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid != search->pid || !IsWindowVisible(window))
        return TRUE;
    wchar_t type[64], title[128];
    if (!GetClassNameW(window, type, 64) || !GetWindowTextW(window, title, 128) ||
        wcscmp(type, L"SDL_app") || !space_wide_equal(title, L"RobloxBeta - Moonlight"))
        return TRUE;
    search->found = window;
    return FALSE;
}

bool space_viewer_alive(const SpaceViewer *viewer)
{
    return viewer->process && WaitForSingleObject(viewer->process, 0) == WAIT_TIMEOUT;
}

HWND space_viewer_window(const SpaceViewer *viewer)
{
    DWORD pid = 0;
    if (!space_viewer_alive(viewer) || !viewer->window || !IsWindow(viewer->window) ||
        !GetWindowThreadProcessId(viewer->window, &pid) || pid != viewer->pid)
        return NULL;
    return viewer->window;
}

static LONG minimum_window(LONG dimension)
{
    return dimension >= 16 ? dimension : 16;
}

static void restore_window(SpaceViewer *viewer)
{
    HWND window = space_viewer_window(viewer);
    if (window) {
        SetParent(window, viewer->previous_parent);
        SetWindowLongPtrW(window, GWL_STYLE, viewer->style);
        SetWindowLongPtrW(window, GWL_EXSTYLE, viewer->extended);
        SetWindowPos(window, NULL, viewer->placement.left, viewer->placement.top,
            minimum_window(viewer->placement.right - viewer->placement.left),
            minimum_window(viewer->placement.bottom - viewer->placement.top),
            SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOZORDER | SWP_ASYNCWINDOWPOS);
    }
    viewer->window = viewer->parent = NULL;
    viewer->fitted = (SIZE){0};
}

bool space_viewer_start(SpaceViewer *viewer, const wchar_t *program, const wchar_t *profile)
{
    if (space_viewer_alive(viewer))
        return true;
    restore_window(viewer);
    SpacePath image, command;
    if (!local_path(program, &image) || !space_wide_equal(space_path_name(image.text), L"Moonlight.exe"))
        return false;
    DWORD attributes = GetFileAttributesW(image.text);
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        return false;
    const int size = swprintf(command.text, SPACE_PATH_CAPACITY,
        L"\"%ls\" stream 127.0.0.1:62461 Desktop --720 --fps 30 "
        L"--display-mode windowed --absolute-mouse --capture-system-keys never --no-hdr --no-quit-after", image.text);
    if (size < 0)
        return false;
    STARTUPINFOW startup = { .cb = sizeof(startup) };
    PROCESS_INFORMATION process;
    if (!CreateProcessW(image.text, command.text, NULL, NULL, FALSE, 0, NULL, profile, &startup, &process))
        return false;
    CloseHandle(process.hThread);
    if (viewer->process) CloseHandle(viewer->process);
    viewer->process = process.hProcess;
    viewer->pid = process.dwProcessId;
    return true;
}

void space_viewer_resize(SpaceViewer *viewer)
{
    RECT area;
    if (!space_viewer_window(viewer) || !viewer->parent || !GetClientRect(viewer->parent, &area))
        return;
    const SIZE next = { minimum_window(area.right), minimum_window(area.bottom) };
    if (next.cx == viewer->fitted.cx && next.cy == viewer->fitted.cy)
        return;
    const UINT frame = viewer->fitted.cx ? 0 : SWP_FRAMECHANGED;
    if (SetWindowPos(viewer->window, NULL, 0, 0, next.cx, next.cy,
        frame | SWP_NOACTIVATE | SWP_NOZORDER | SWP_ASYNCWINDOWPOS))
        viewer->fitted = next;
}

bool space_viewer_attach(SpaceViewer *viewer, HWND viewport)
{
    if (space_viewer_window(viewer) && GetParent(viewer->window) == viewport)
        return true;
    if (!space_viewer_alive(viewer) || !IsWindow(viewport))
        return false;
    restore_window(viewer);
    StreamSearch search = { .pid = viewer->pid };
    EnumWindows(find_stream, (LPARAM)&search);
    if (!search.found)
        return false;
    viewer->window = search.found;
    viewer->previous_parent = GetParent(search.found);
    viewer->style = GetWindowLongPtrW(search.found, GWL_STYLE);
    viewer->extended = GetWindowLongPtrW(search.found, GWL_EXSTYLE);
    GetWindowRect(search.found, &viewer->placement);
    ShowWindow(search.found, SW_RESTORE);
    const LONG_PTR decorations = WS_POPUP | WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
    SetWindowLongPtrW(search.found, GWL_STYLE, (viewer->style & ~decorations) | WS_CHILD);
    SetWindowLongPtrW(search.found, GWL_EXSTYLE, viewer->extended & ~(LONG_PTR)WS_EX_APPWINDOW);
    SetParent(search.found, viewport);
    if (GetParent(search.found) != viewport) {
        restore_window(viewer);
        return false;
    }
    viewer->parent = viewport;
    space_viewer_resize(viewer);
    ShowWindow(search.found, SW_SHOWNA);
    return true;
}

bool space_viewer_focus(const SpaceViewer *viewer, bool input_locked)
{
    HWND window = space_viewer_window(viewer);
    if (input_locked || !window || !viewer->parent || GetForegroundWindow() != GetAncestor(window, GA_ROOT))
        return false;
    const DWORD target = GetWindowThreadProcessId(window, NULL), caller = GetCurrentThreadId();
    if (!target || (target != caller && !AttachThreadInput(caller, target, TRUE)))
        return false;
    SetFocus(window);
    const bool focused = GetFocus() == window;
    if (target != caller) AttachThreadInput(caller, target, FALSE);
    return focused;
}

void space_viewer_request_close(SpaceViewer *viewer)
{
    HWND current = space_viewer_window(viewer);
    if (!current && space_viewer_alive(viewer)) {
        StreamSearch search = { .pid = viewer->pid };
        EnumWindows(find_stream, (LPARAM)&search);
        current = search.found;
    }
    if (current) PostMessageW(current, WM_CLOSE, 0, 0);
    restore_window(viewer);
}

bool space_viewer_terminate(SpaceViewer *viewer)
{
    if (space_viewer_alive(viewer) && !TerminateProcess(viewer->process, 1) && space_viewer_alive(viewer))
        return false;
    viewer->window = viewer->parent = NULL;
    viewer->fitted = (SIZE){0};
    return true;
}

void space_viewer_free(SpaceViewer *viewer)
{
    restore_window(viewer);
    if (viewer->process) CloseHandle(viewer->process);
    *viewer = (SpaceViewer){0};
}
