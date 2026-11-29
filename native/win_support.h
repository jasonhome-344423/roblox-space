#ifndef SPACE_WIN_SUPPORT_H
#define SPACE_WIN_SUPPORT_H

#include <windows.h>
#include <shlobj.h>
#include "reconnect.h"

#define SPACE_PATH_CAPACITY 32768
#define SPACE_ID_CAPACITY 37

typedef struct {
    wchar_t text[SPACE_PATH_CAPACITY];
} SpacePath;

typedef struct {
    char *data;
    size_t size;
} SpaceBytes;

typedef bool (*SpaceProcessVisitor)(void *context, DWORD pid);

bool space_path_join(SpacePath *out, const wchar_t *directory, const wchar_t *leaf);
bool space_path_parent(SpacePath *path);
const wchar_t *space_path_name(const wchar_t *path);
bool space_module_path(SpacePath *out);
bool space_known_folder(SpacePath *out, const KNOWNFOLDERID *id);
bool space_wide_equal(const wchar_t *a, const wchar_t *b);

SpaceTime space_filetime(FILETIME time);
SpaceTime space_utc_now(void);
bool space_new_id(char out[SPACE_ID_CAPACITY]);
bool space_valid_id(const char *text);
bool space_read_state(const wchar_t *path, size_t limit, SpaceBytes *out);
bool space_read_bytes(const wchar_t *path, size_t limit, SpaceBytes *out);
bool space_publish(const wchar_t *path, const void *data, size_t size);
void space_bytes_free(SpaceBytes *bytes);

bool space_workspace_session(void);
SpaceTime space_process_start(DWORD pid);
bool space_each_process(const wchar_t *image, const DWORD *session, SpaceProcessVisitor visit, void *context);
HWND space_main_window(DWORD pid);

#endif
