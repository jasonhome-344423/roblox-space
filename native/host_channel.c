#include "host_channel.h"

#include <stdio.h>
#include <string.h>

bool space_channel_status(const SpaceChannel *channel, DWORD session, DWORD pid, SpaceTime now, SpaceBytes *out)
{
    *out = (SpaceBytes){0};
    SpacePath file;
    if (!session || !pid || !space_path_join(&file, channel->folder, L"worker-status") ||
        !space_read_state(file.text, 4096, out))
        return false;
    if (space_status_matches(out->data, session, pid, now))
        return true;
    space_bytes_free(out);
    return false;
}

bool space_channel_heartbeat(const SpaceChannel *channel, SpaceTime now)
{
    SpacePath file;
    char timestamp[SPACE_TIMESTAMP_CAPACITY];
    return space_format_utc(now, false, timestamp) &&
        space_path_join(&file, channel->folder, L"host-heartbeat") &&
        space_publish(file.text, timestamp, strlen(timestamp));
}

bool space_channel_click(const SpaceChannel *channel, SpaceClickControl *click, bool enabled)
{
    SpaceClickControl update = *click;
    SpacePath file;
    char id[SPACE_ID_CAPACITY];
    if (!space_new_id(id) || !space_path_join(&file, channel->folder, L"host-command"))
        return false;
    const int length = snprintf(update.command, sizeof(update.command), "%s|%s", enabled ? "on" : "off", id);
    if (length <= 0 || length >= (int)sizeof(update.command) || !space_publish(file.text, update.command, (size_t)length))
        return false;
    update.pending = true;
    update.desired = enabled;
    if (enabled)
        update.locked = true;
    *click = update;
    return true;
}

void space_channel_click_status(SpaceClickControl *click, const char *record)
{
    const SpaceField clicking = space_field(record, "clicking");
    const bool active = space_field_equal(clicking, "True");
    if (!active && !space_field_equal(clicking, "False"))
        return;
    if (click->command[0] && space_field_equal(space_field(record, "command"), click->command)) {
        click->pending = false;
        click->desired = active;
    }
    if (active)
        click->locked = true;
    else if (!click->pending)
        click->locked = false;
}

SpacePointLoss space_channel_point_loss(const char *record, const char *confirmation)
{
    if (!*confirmation || !space_field_equal(space_field(record, "pointConfirmed"), "False") ||
        !space_field_equal(space_field(record, "pointLossId"), confirmation))
        return SPACE_POINT_KEPT;
    const SpaceField reason = space_field(record, "pointLoss");
    if (space_field_equal(reason, "place-changed")) return SPACE_POINT_PLACE_CHANGED;
    if (space_field_equal(reason, "player-changed")) return SPACE_POINT_PLAYER_CHANGED;
    return SPACE_POINT_KEPT;
}

bool space_channel_begin(SpaceChannel *channel, SpaceMessage *request, SpaceTime deadline)
{
    SpacePath file;
    if (channel->id[0] || !space_new_id(request->id) ||
        !space_path_join(&file, channel->folder, L"space-ui-command"))
        return false;
    SpaceBytes text;
    if (!space_message_write(request, &text))
        return false;
    const bool written = space_publish(file.text, text.data, text.size);
    space_bytes_free(&text);
    if (!written)
        return false;
    channel->deadline = deadline;
    memcpy(channel->id, request->id, sizeof(channel->id));
    memcpy(channel->action, request->action, sizeof(channel->action));
    return true;
}

bool space_channel_reply(SpaceChannel *channel, SpaceTime now, SpaceMessage *reply)
{
    if (!channel->id[0])
        return false;
    SpacePath file;
    SpaceBytes text;
    if (space_path_join(&file, channel->folder, L"space-ui-reply") &&
        space_read_state(file.text, 4096, &text)) {
        const bool matches = space_message_read(text.data, text.size, reply) &&
            !strcmp(reply->id, channel->id) && !strcmp(reply->action, channel->action);
        space_bytes_free(&text);
        if (matches) {
            space_channel_cancel(channel);
            return true;
        }
    }
    if (now < channel->deadline)
        return false;
    *reply = (SpaceMessage){ .error = "空间未回应，请确认工作区仍在运行。" };
    memcpy(reply->id, channel->id, sizeof(reply->id));
    memcpy(reply->action, channel->action, sizeof(reply->action));
    space_channel_cancel(channel);
    return true;
}

void space_channel_cancel(SpaceChannel *channel)
{
    channel->id[0] = '\0';
    channel->action[0] = '\0';
    channel->deadline = 0;
}
