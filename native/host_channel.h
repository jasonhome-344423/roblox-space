#ifndef SPACE_HOST_CHANNEL_H
#define SPACE_HOST_CHANNEL_H

#include "workspace_protocol.h"

typedef struct {
    bool desired, locked, pending;
    char command[SPACE_CLICK_COMMAND_CAPACITY];
} SpaceClickControl;

typedef enum { SPACE_POINT_KEPT, SPACE_POINT_PLACE_CHANGED, SPACE_POINT_PLAYER_CHANGED } SpacePointLoss;

typedef struct {
    const wchar_t *folder;
    SpaceTime deadline;
    char id[SPACE_ID_CAPACITY];
    char action[SPACE_ACTION_CAPACITY];
} SpaceChannel;

bool space_channel_status(const SpaceChannel *channel, DWORD session, DWORD pid, SpaceTime now, SpaceBytes *out);
bool space_channel_heartbeat(const SpaceChannel *channel, SpaceTime now);
bool space_channel_click(const SpaceChannel *channel, SpaceClickControl *click, bool enabled);
void space_channel_click_status(SpaceClickControl *click, const char *record);
SpacePointLoss space_channel_point_loss(const char *record, const char *confirmation);
bool space_channel_begin(SpaceChannel *channel, SpaceMessage *request, SpaceTime deadline);
bool space_channel_reply(SpaceChannel *channel, SpaceTime now, SpaceMessage *reply);
void space_channel_cancel(SpaceChannel *channel);

#endif
