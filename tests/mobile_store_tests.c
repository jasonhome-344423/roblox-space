#include "mobile_alerts.h"

#include <roapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static _Noreturn void fail(const char *description)
{
    fprintf(stderr, "%s (Windows error %lu)\n", description, GetLastError());
    exit(EXIT_FAILURE);
}

#define check(ok, description) do { if (!(ok)) fail(description); } while (0)

int main(void)
{
    check(SUCCEEDED(RoInitialize(RO_INIT_MULTITHREADED)), "initialize WinRT");
    wchar_t temp[MAX_PATH], directory[MAX_PATH], path[MAX_PATH] = {0}, backup[MAX_PATH] = {0};
    const DWORD length = GetTempPathW(MAX_PATH, temp);
    check(length && length < MAX_PATH && GetTempFileNameW(temp, L"rbm", 0, directory) &&
        DeleteFileW(directory) && CreateDirectoryW(directory, NULL), "create a temporary settings directory");
    check(swprintf(path, MAX_PATH, L"%ls\\phone.dat", directory) > 0 &&
        swprintf(backup, MAX_PATH, L"%ls.settings-backup", path) > 0, "build fixture paths");

    SpaceMobileSettings loaded = {.phone = true};
    check(space_mobile_load(path, &loaded) && !loaded.phone && !loaded.cloud && !loaded.token[0],
        "missing settings produce empty defaults");
    check(!space_mobile_save(directory, &loaded), "refuse to overwrite a directory");
    const SpaceMobileSettings fixture = {.token = "123456789:mock_telegram_secret_for_ctest",
        .chat = "9223372036854775807", .ping_url = "https://hc-ping.com/ffffffff-ffff-ffff-ffff-ffffffffffff",
        .cloud_key = "mock_healthchecks_secret_for_ctest"};
    check(space_mobile_save(path, &fixture) && space_mobile_load(path, &loaded) &&
        loaded.phone && loaded.cloud && !strcmp(loaded.token, fixture.token) &&
        !strcmp(loaded.chat, fixture.chat) && !strcmp(loaded.ping_url, fixture.ping_url) &&
        !strcmp(loaded.cloud_key, fixture.cloud_key), "round-trip real DPAPI with fake credentials");
    check(!space_chat_id("9223372036854775808") && !space_chat_id("0") &&
        !space_chat_id("-1") && !space_check_id("https://hc-ping.com/FFFFFFFF-FFFF-FFFF-FFFF-FFFFFFFFFFFF"),
        "reject invalid identifiers at the accepted format boundaries");
    SpaceMobileSettings invalid = fixture;
    invalid.phone = true;
    strcpy_s(invalid.token, sizeof(invalid.token), "bad");
    check(!space_mobile_save(path, &invalid) && space_mobile_load(path, &loaded) &&
        !strcmp(loaded.token, fixture.token), "invalid save leaves a valid stored file intact");

    SpaceBytes encoded = {0};
    check(space_read_state(path, 65536, &encoded) && encoded.data && encoded.size > 32 &&
        !strstr(encoded.data, fixture.token) && !strstr(encoded.data, fixture.cloud_key), "secrets are not stored as plaintext");
    check(MoveFileW(path, backup) && space_mobile_load(path, &loaded) && loaded.phone && loaded.cloud,
        "recover the protected backup if the primary file is absent");
    encoded.data[encoded.size / 2] = encoded.data[encoded.size / 2] == 'A' ? 'B' : 'A';
    check(space_publish(path, encoded.data, encoded.size), "write a tampered primary buffer");
    check(!space_mobile_load(path, &loaded) && !strcmp(loaded.token, fixture.token),
        "tampering is detected and the failed read leaves the caller's last settings intact");
    space_bytes_free(&encoded);
    SecureZeroMemory(&loaded, sizeof(loaded));
    check(DeleteFileW(path) && DeleteFileW(backup) && RemoveDirectoryW(directory), "clean up temporary settings files");
    RoUninitialize();
    return EXIT_SUCCESS;
}
