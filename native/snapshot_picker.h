#ifndef SPACE_SNAPSHOT_PICKER_H
#define SPACE_SNAPSHOT_PICKER_H

#include "win_support.h"

RECT space_fit_snapshot(RECT area, SIZE source);
bool space_map_snapshot(RECT area, SIZE source, POINT point, POINT *out);
bool space_pick_snapshot(HWND owner, const wchar_t *path, SIZE expected, bool english, POINT *out);

#endif
