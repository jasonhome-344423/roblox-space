#include "mobile_alerts.h"

#include <process.h>
#include <roapi.h>
#include <stdlib.h>
#include <string.h>

struct SpaceMobileJob {
    volatile LONG refs;
    HANDLE thread;
    SpaceMobileJobType type;
    SpaceMobileSettings settings;
    SpaceMobileResult result;
    char text[4097];
};

static void release_job(SpaceMobileJob *job)
{
    if (InterlockedDecrement(&job->refs) == 0) {
        SecureZeroMemory(job, sizeof(*job));
        free(job);
    }
}

static unsigned __stdcall do_job(void *data)
{
    SpaceMobileJob *job = data;
    SpaceMobileResult *result = &job->result;
    if (FAILED(RoInitialize(RO_INIT_MULTITHREADED))) {
        result->error = SPACE_MOBILE_CONNECTION;
        release_job(job);
        return 0;
    }
    switch (job->type) {
    case SPACE_JOB_NETWORK: result->network = space_mobile_network(); break;
    case SPACE_JOB_PHONE: result->error = space_telegram_bot(job->settings.token, result->text); break;
    case SPACE_JOB_BIND: result->error = space_bind_telegram(job->settings.token, job->text, result->text); break;
    case SPACE_JOB_VERIFY: result->error = space_verify_cloud(&job->settings); break;
    case SPACE_JOB_CHECK: result->error = space_check_cloud(&job->settings); break;
    case SPACE_JOB_PING:
        result->error = space_ping_cloud(&job->settings);
        if (!result->error)
            result->pinged = space_utc_now();
        break;
    case SPACE_JOB_SEND: result->error = space_send_telegram(&job->settings, job->text); break;
    case SPACE_JOB_PAUSE: result->error = space_pause_cloud(&job->settings); break;
    }
    RoUninitialize();
    release_job(job);
    return 0;
}

SpaceMobileJob *space_mobile_job(SpaceMobileJobType type, const SpaceMobileSettings *settings, const char *text)
{
    if (text && strlen(text) > 4096) return NULL;
    SpaceMobileJob *job = calloc(1, sizeof(*job));
    if (!job) return NULL;
    job->refs = 2;
    job->type = type;
    if (settings) job->settings = *settings;
    if (text) strcpy_s(job->text, sizeof(job->text), text);
    job->thread = (HANDLE)_beginthreadex(NULL, 0, do_job, job, 0, NULL);
    if (job->thread)
        return job;
    SecureZeroMemory(job, sizeof(*job));
    free(job);
    return NULL;
}

void space_mobile_job_free(SpaceMobileJob *job)
{
    if (!job) return;
    CloseHandle(job->thread);
    release_job(job);
}

bool space_mobile_collect(SpaceMobileJob **job, SpaceMobileResult *result)
{
    if (!*job || WaitForSingleObject((*job)->thread, 0) != WAIT_OBJECT_0) return false;
    *result = (*job)->result;
    space_mobile_job_free(*job);
    *job = NULL;
    return true;
}

