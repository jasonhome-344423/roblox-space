#include "host_lifecycle.h"
#include "space_json.h"

#include <math.h>
#include <shellapi.h>
#include <string.h>
#include <wchar.h>

const char *space_exit_request(SpaceExit mode)
{
    return mode == SPACE_EXIT_KEEP_DUO ? "keep-duo" : "all-components";
}

SpaceExit space_parse_exit(const char *text)
{
    return !strcmp(text, space_exit_request(SPACE_EXIT_KEEP_DUO)) ? SPACE_EXIT_KEEP_DUO : SPACE_EXIT_ALL;
}

bool space_exit_confirmed(SpaceExit mode, const SpaceMessage *reply)
{
    return reply->ok && (!strcmp(reply->action, "components-stopped") ||
        !strcmp(reply->action, "components-not-owned") ||
        (mode == SPACE_EXIT_KEEP_DUO && !strcmp(reply->action, "workspace-kept")));
}

bool space_parse_workspace_ready(const char *text, size_t size, const char *id,
    DWORD host_session, SpaceTime now, SpaceWorkspaceReady *out)
{
    if (!size || size > 1024 || !space_valid_id(id))
        return false;
    SpaceJson *json = space_json_parse(text, size);
    if (!json)
        return false;
    char request[SPACE_ID_CAPACITY], timestamp[SPACE_TIMESTAMP_CAPACITY];
    SpaceTime time = 0;
    double session = 0;
    const bool ok = space_json_text(json, L"Id", request, sizeof(request)) && !strcmp(id, request) &&
        space_json_number(json, L"Session", 0, &session) && isfinite(session) && session > 0 &&
        session < MAXDWORD && session != host_session && floor(session) == session &&
        space_json_text(json, L"At", timestamp, sizeof(timestamp)) && space_parse_utc(timestamp, strlen(timestamp), &time) &&
        (time < now ? now - time <= 120 * SPACE_SECOND : time - now <= 2 * SPACE_SECOND);
    space_json_free(json);
    if (ok)
        *out = (SpaceWorkspaceReady){ (DWORD)session, time };
    return ok;
}

bool space_lifecycle_path(const SpaceLifecycle *lifecycle, const wchar_t *prefix, SpacePath *out)
{
    wchar_t leaf[100];
    return space_valid_id(lifecycle->id) &&
        swprintf(leaf, sizeof(leaf) / sizeof(leaf[0]), L"%ls%hs", prefix, lifecycle->id) >= 0 &&
        space_path_join(out, lifecycle->folder, leaf);
}

bool space_lifecycle_running(const SpaceLifecycle *lifecycle)
{
    return lifecycle->owner && WaitForSingleObject(lifecycle->owner, 0) == WAIT_TIMEOUT;
}

bool space_lifecycle_start(SpaceLifecycle *lifecycle, const wchar_t *application, bool cleanup_only)
{
    if (space_lifecycle_running(lifecycle))
        return true;
    const DWORD attrs = GetFileAttributesW(lifecycle->folder);
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
        (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
        return false;
    const DWORD host = GetCurrentProcessId();
    const SpaceTime created = space_process_start(host);
    char timestamp[SPACE_TIMESTAMP_CAPACITY], id[SPACE_ID_CAPACITY];
    SpacePath executable;
    if (!created || !space_format_utc(created, true, timestamp) || !space_new_id(id) ||
        !space_path_join(&executable, application, L"RobloxSpaceManager.exe"))
        return false;
    const DWORD executable_attributes = GetFileAttributesW(executable.text);
    if (executable_attributes == INVALID_FILE_ATTRIBUTES ||
        (executable_attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        return false;
    wchar_t arguments[160];
    if (swprintf(arguments, sizeof(arguments) / sizeof(arguments[0]), L"%ls %lu %hs \"%hs\"",
        cleanup_only ? L"--cleanup" : L"--manage", host, id, timestamp) < 0)
        return false;
    space_lifecycle_forget(lifecycle);
    SHELLEXECUTEINFOW options = { .cbSize = sizeof(options), .lpVerb = L"runas",
        .fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI,
        .lpFile = executable.text, .lpParameters = arguments, .lpDirectory = application, .nShow = SW_HIDE };
    if (!ShellExecuteExW(&options) || !options.hProcess)
        return false;
    memcpy(lifecycle->id, id, sizeof(lifecycle->id));
    lifecycle->owner = options.hProcess;
    return true;
}

bool space_lifecycle_stop(const SpaceLifecycle *lifecycle, SpaceExit mode)
{
    if (!lifecycle->owner)
        return true;
    SpacePath path;
    const char *request = space_exit_request(mode);
    return space_lifecycle_path(lifecycle, SPACE_EXIT_MARKER, &path) &&
        space_publish(path.text, request, strlen(request));
}

bool space_lifecycle_ready(const SpaceLifecycle *lifecycle, SpaceTime now, SpaceWorkspaceReady *out)
{
    SpacePath path;
    DWORD host_session;
    SpaceBytes data;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &host_session) ||
        !space_lifecycle_path(lifecycle, L"space-startup-ready-", &path) ||
        !space_read_state(path.text, 1024, &data))
        return false;
    const bool ok = space_parse_workspace_ready(data.data, data.size, lifecycle->id, host_session, now, out);
    space_bytes_free(&data);
    return ok;
}

bool space_lifecycle_message(const SpaceLifecycle *lifecycle, const wchar_t *prefix, SpaceMessage *out)
{
    SpacePath path;
    SpaceBytes data;
    if (!space_lifecycle_path(lifecycle, prefix, &path) || !space_read_state(path.text, 4096, &data))
        return false;
    const bool ok = space_message_read(data.data, data.size, out) && !strcmp(out->id, lifecycle->id);
    space_bytes_free(&data);
    return ok;
}

void space_lifecycle_forget(SpaceLifecycle *lifecycle)
{
    if (space_lifecycle_running(lifecycle))
        return;
    if (lifecycle->owner) {
        static const wchar_t *const markers[] = {
            L"space-components-ready-", L"space-components-result-", L"space-startup-ready-",
            L"space-startup-stage-", SPACE_EXIT_MARKER
        };
        SpacePath path;
        for (size_t i = 0; i < sizeof(markers) / sizeof(markers[0]); ++i)
            if (space_lifecycle_path(lifecycle, markers[i], &path))
                DeleteFileW(path.text);
        CloseHandle(lifecycle->owner);
    }
    lifecycle->owner = NULL;
    lifecycle->id[0] = '\0';
}
