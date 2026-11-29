#ifndef SPACE_WORKSPACE_INPUT_H
#define SPACE_WORKSPACE_INPUT_H

#include "win_support.h"

typedef struct {
    HWND window;
    DWORD pid;
    SpaceTime started;
    SIZE size;
} SpaceGameWindow;

typedef struct {
    SpaceGameWindow game;
    POINT point;
    POINT expected;
} SpacePointer;

typedef struct {
    void *context;
    bool (*move)(void *);
    bool (*verify)(void *);
    bool (*left)(void *, bool down);
} SpacePointerBackend;

typedef struct {
    bool moved;
    bool down;
    uint64_t due;
    uint64_t step;
} SpaceClick;

typedef enum { SPACE_CLICK_IDLE, SPACE_CLICK_SENT, SPACE_CLICK_UNAVAILABLE } SpaceClickEvent;

SpaceGameWindow space_current_game(DWORD session);
SpaceGameWindow space_game_window(DWORD pid, SpaceTime started);
bool space_game_valid(const SpaceGameWindow *game);
bool space_same_game(const SpaceGameWindow *left, const SpaceGameWindow *right);
bool space_allows_point(SIZE source, SIZE current, POINT point);
bool space_capture_png(const SpaceGameWindow *game, SpaceBytes *out);
SpacePointerBackend space_pointer_backend(SpacePointer *pointer);
bool space_click_stop(SpaceClick *click, const SpacePointerBackend *pointer);
SpaceClickEvent space_click_tick(SpaceClick *click, uint64_t now, bool allowed, const SpacePointerBackend *pointer);

#endif
