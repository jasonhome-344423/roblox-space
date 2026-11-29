#ifndef SPACE_VIEWER_H
#define SPACE_VIEWER_H

#include "win_support.h"

typedef struct {
    HANDLE process;
    DWORD pid;
    HWND window, parent, previous_parent;
    LONG_PTR style, extended;
    RECT placement;
    SIZE fitted;
} SpaceViewer;

bool space_paired_ini(const char *ini);
bool space_viewer_clean_ini(const char *ini, SpaceBytes *out);
bool space_paired_profile(const wchar_t *profile);
bool space_prepare_pairing(const wchar_t *profile);
bool space_prepare_viewer(const wchar_t *paired, const wchar_t *profile);
bool space_viewer_start(SpaceViewer *viewer, const wchar_t *program, const wchar_t *profile);
bool space_viewer_alive(const SpaceViewer *viewer);
HWND space_viewer_window(const SpaceViewer *viewer);
bool space_viewer_attach(SpaceViewer *viewer, HWND viewport);
void space_viewer_resize(SpaceViewer *viewer);
bool space_viewer_focus(const SpaceViewer *viewer, bool input_locked);
void space_viewer_request_close(SpaceViewer *viewer);
bool space_viewer_terminate(SpaceViewer *viewer);
void space_viewer_free(SpaceViewer *viewer);

#endif
