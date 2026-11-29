#ifndef SPACE_VIEWER_SHIELD_H
#define SPACE_VIEWER_SHIELD_H

#include "win_support.h"

typedef struct {
    HWND owner, viewport, window;
    bool locked;
} SpaceViewerShield;

bool space_shield_create(SpaceViewerShield *shield, HWND owner, HWND viewport);
void space_shield_lock(SpaceViewerShield *shield, bool locked);
void space_shield_sync(SpaceViewerShield *shield);
void space_shield_free(SpaceViewerShield *shield);

#endif
