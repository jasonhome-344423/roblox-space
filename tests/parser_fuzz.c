#include "space_json.h"
#include "workspace_protocol.h"

#include <roapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef bool (*Probe)(const char *data, size_t size);

static bool log_probe(const char *data, size_t size)
{
    const SpaceLogEvent event = space_parse_log_line(data, size);
    return event.signal >= SPACE_SIGNAL_NONE && event.signal <= SPACE_SIGNAL_BLOCKED &&
        memchr(event.place, '\0', sizeof(event.place)) &&
        (event.signal != SPACE_SIGNAL_JOINING || event.place[0]);
}

static bool json_probe(const char *data, size_t size)
{
    SpaceJson *json = space_json_parse(data, size);
    if (!json)
        return true;
    char text[64];
    bool ok = !space_json_text(json, L"text", text, sizeof(text)) || memchr(text, '\0', sizeof(text));
    SpaceJson *child = space_json_child(json, L"item");
    space_json_free(child);
    space_json_array_object(json, L"array", 0, &child);
    space_json_free(child);
    SpaceBytes encoded = {0};
    if (space_json_serialize(json, &encoded)) {
        SpaceJson *copy = space_json_parse(encoded.data, encoded.size);
        ok = ok && copy != NULL;
        space_json_free(copy);
        space_bytes_free(&encoded);
    }
    space_json_free(json);
    return ok;
}

static bool message_probe(const char *data, size_t size)
{
    SpaceMessage message;
    if (!space_message_read(data, size, &message))
        return true;
    SpaceBytes encoded = {0};
    if (!space_valid_id(message.id) || !space_message_write(&message, &encoded))
        return false;
    SpaceMessage copy;
    const bool ok = encoded.size > SPACE_MESSAGE_LIMIT ||
        (space_message_read(encoded.data, encoded.size, &copy) &&
            !strcmp(copy.id, message.id) && !strcmp(copy.action, message.action) &&
            !strcmp(copy.error, message.error) && copy.ok == message.ok && copy.worker_pid == message.worker_pid &&
            copy.x == message.x && copy.y == message.y && copy.width == message.width && copy.height == message.height);
    space_bytes_free(&encoded);
    return ok;
}

static uint32_t random_word(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *state = x;
}

static bool run_corpus(Probe probe, const char *const *corpus, size_t count)
{
    for (size_t i = 0; i < count; ++i)
        for (size_t size = 0; size <= strlen(corpus[i]); ++size)
            if (!probe(corpus[i], size)) {
                fprintf(stderr, "prefix invariant failed for seed %zu, length %zu\n", i, size);
                return false;
            }

    uint32_t state = UINT32_C(0xb4226d51);
    char bytes[SPACE_MESSAGE_LIMIT + 1];
    for (unsigned i = 0; i < 2048; ++i) {
        size_t size;
        if (i % 4) {
            const char *seed = corpus[i % count];
            size = strlen(seed);
            memcpy(bytes, seed, size);
            const unsigned edits = 1 + random_word(&state) % 8;
            for (unsigned j = 0; j < edits; ++j) {
                const size_t offset = random_word(&state) % size;
                bytes[offset] = (char)random_word(&state);
            }
        } else {
            size = (i % 64 != 0) ? random_word(&state) % 256 : sizeof(bytes);
            for (size_t j = 0; j < size; ++j)
                bytes[j] = (char)random_word(&state);
        }
        if (!probe(bytes, size)) {
            fprintf(stderr, "mutation invariant failed at iteration %u, length %zu\n", i, size);
            return false;
        }
    }
    return true;
}

int main(int argc, char **argv)
{
    static const char *const log[] = {
        "2026-10-23T04:01:02.123Z,0.000,[FLog::Output] ! Joining game 'session' place 123456",
        "[FLog::Network] Disconnected from server for reason: Player:277",
        "[FLog::Network] Lost connection with reason : Lost connection to the game server, please reconnect",
        "[FLog::Network] Client has been disconnected with reason: Disconnected from game, please reconnect",
        "\xef\xbb\xbf[FLog::Network] serverId: 1",
        "[FLog::SingleSurfaceApp] leaveUGCGameInternal:",
    };
    static const char *const json[] = {
        "{\"text\":\"华语\",\"array\":[{\"text\":\"ok\"},null],\"item\":{\"value\":2}}",
        "{\"text\":\"\\u0000\",\"array\":[true,0],\"item\":false}",
        "{\"text\":\"\\uD83D\\uDE00\"}",
        "{\"item\":[[[[[[null]]]]]]}",
    };
    static const char *const message[] = {
        "{\"Id\":\"ffffffff-ffff-ffff-ffff-ffffffffffff\",\"Action\":\"point\",\"X\":10,\"Y\":12,\"Width\":1280,\"Height\":720}",
        "{\"Id\":\"ffffffff-ffff-ffff-ffff-ffffffffffff\",\"Action\":\"shutdown\",\"Error\":\"未退出\",\"WorkerPid\":4294967295}",
        "{\"Id\":\"ffffffff-ffff-ffff-ffff-ffffffffffff\",\"Action\":\"point\",\"X\":2147483648,\"Y\":0.5}",
        "{\"Id\":\"not-a-guid\",\"Action\":true}",
    };
    if (argc != 2 || FAILED(RoInitialize(RO_INIT_MULTITHREADED)))
        return EXIT_FAILURE;
    bool ok = false;
    if (!strcmp(argv[1], "log"))
        ok = run_corpus(log_probe, log, sizeof(log) / sizeof(log[0]));
    else if (!strcmp(argv[1], "json"))
        ok = run_corpus(json_probe, json, sizeof(json) / sizeof(json[0]));
    else if (!strcmp(argv[1], "message"))
        ok = run_corpus(message_probe, message, sizeof(message) / sizeof(message[0]));
    RoUninitialize();
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
