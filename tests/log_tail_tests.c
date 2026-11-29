#include "log_tail.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool write_record(const wchar_t *path, const void *data, DWORD size, bool append)
{
    HANDLE file = CreateFileW(path, append ? FILE_APPEND_DATA : GENERIC_WRITE, FILE_SHARE_READ,
        NULL, append ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD written;
    const bool ok = WriteFile(file, data, size, &written, NULL) && written == size;
    CloseHandle(file);
    return ok;
}

#define CHECK(condition) do { if (!(condition)) { fprintf(stderr, "Failed: %s\n", #condition); goto finish; } } while (0)

int main(void)
{
    int result = EXIT_FAILURE;
    SpacePath directory = {0}, sample = {0}, deep = {0}, crash = {0};
    SpaceLogRead read = {0};
    SpaceLogTail *tail = NULL;
    char *line = NULL;
    bool created = false;
    wchar_t temp[SPACE_PATH_CAPACITY];
    char id[SPACE_ID_CAPACITY];
    const DWORD length = GetTempPathW(SPACE_PATH_CAPACITY, temp);
    CHECK(length && length < SPACE_PATH_CAPACITY && space_new_id(id));
    CHECK(swprintf(directory.text, SPACE_PATH_CAPACITY, L"%lsRobloxSpaceC-%hs", temp, id) > 0);
    CHECK(CreateDirectoryW(directory.text, NULL));
    created = true;
    CHECK(space_path_join(&sample, directory.text, L"active_Player_test.log"));
    CHECK(space_path_join(&deep, directory.text, L"long_Player_test.log"));
    CHECK(space_path_join(&crash, directory.text, L"bad_Player_CrashHandler.log"));
    tail = space_log_tail_create();
    CHECK(tail);

    const char baseline[] = "[FLog::Output] ! Joining game 'public' place 1234 at x\n"
        "[FLog::Network] serverId: live\n";
    const char failure[] = "[FLog::Network] Sending disconnect with reason: 278\n";
    CHECK(write_record(sample.text, baseline, sizeof(baseline) - 1, false));
    CHECK(space_log_tail_read(tail, sample.text, false, &read) && read.baseline && read.count == 2);
    space_log_read_free(&read);
    CHECK(write_record(sample.text, failure, sizeof(failure) - 3, true));
    CHECK(space_log_tail_read(tail, sample.text, false, &read) && !read.baseline && !read.count);
    space_log_read_free(&read);
    CHECK(write_record(sample.text, failure + sizeof(failure) - 3, 2, true));
    CHECK(space_log_tail_read(tail, sample.text, false, &read) && read.count == 1 && read.events[0].code == 278);
    space_log_read_free(&read);
    CHECK(space_log_tail_read(tail, sample.text, false, &read) && !read.count);
    space_log_read_free(&read);
    CHECK(write_record(sample.text, baseline, sizeof(baseline) - 1, false));
    char changed[sizeof(failure)];
    memcpy(changed, failure, sizeof(failure));
    changed[sizeof(failure) - 3] = '7';
    CHECK(write_record(sample.text, changed, sizeof(changed) - 1, true));
    CHECK(space_log_tail_read(tail, sample.text, false, &read) &&
        read.baseline && read.count == 3 && read.events[2].code == 277);
    space_log_read_free(&read);
    CHECK(write_record(sample.text, "", 0, false));
    CHECK(space_log_tail_read(tail, sample.text, false, &read) && read.baseline && !read.count);
    space_log_read_free(&read);

    line = malloc(70001);
    CHECK(line);
    memset(line, 'x', 70000);
    line[65000] = '\n';
    CHECK(write_record(deep.text, baseline, sizeof(baseline) - 1, false));
    for (unsigned i = 0; i < 37; ++i)
        CHECK(write_record(deep.text, line, 65001, true));
    CHECK(write_record(deep.text, failure, sizeof(failure) - 1, true));
    CHECK(space_log_tail_read(tail, deep.text, false, &read) && read.baseline && read.count == 3 &&
        !strcmp(read.events[0].place, "1234"));
    space_log_read_free(&read);
    line[65000] = 'x';
    CHECK(write_record(deep.text, line, 70000, true));
    const char fake_connection[] = "[FLog::Network] serverId: false\n";
    CHECK(write_record(deep.text, fake_connection, sizeof(fake_connection) - 1, true));
    CHECK(write_record(deep.text, failure, sizeof(failure) - 1, true));
    CHECK(space_log_tail_read(tail, deep.text, false, &read) && read.count == 1 && read.events[0].code == 278);
    space_log_read_free(&read);
    CHECK(write_record(crash.text, failure, sizeof(failure) - 1, false));
    SpacePath latest;
    CHECK(space_latest_player_log(directory.text, 0, &latest) &&
        !space_wide_equal(latest.text, crash.text));
    CHECK(!space_latest_player_log(directory.text, space_utc_now() + 3600 * SPACE_SECOND, &latest));

    CHECK(space_publish(sample.text, "\xef\xbb\xbfhello", 8));
    SpaceBytes data;
    CHECK(space_read_state(sample.text, 24, &data));
    const bool has_hello = data.size == 5 && !strcmp(data.data, "hello");
    space_bytes_free(&data);
    CHECK(has_hello);
    CHECK(!space_read_state(sample.text, 4, &data) && GetLastError() == ERROR_FILE_TOO_LARGE);
    puts("Log tail and Windows state I/O checks passed");
    result = EXIT_SUCCESS;
finish:
    free(line);
    space_log_read_free(&read);
    space_log_tail_free(tail);
    if (created) {
        if (sample.text[0]) DeleteFileW(sample.text);
        if (deep.text[0]) DeleteFileW(deep.text);
        if (crash.text[0]) DeleteFileW(crash.text);
        RemoveDirectoryW(directory.text);
    }
    return result;
}
