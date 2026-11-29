#define COBJMACROS
#include "manager_task_definition.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static _Noreturn void fail(const char *why)
{
    fprintf(stderr, "%s (Windows error %lu)\n", why, GetLastError());
    exit(EXIT_FAILURE);
}

#define check(test, why) do { if (!(test)) fail(why); } while (0)

static void test_definition(void)
{
    ITaskService *service = NULL;
    ITaskDefinition *definition = NULL;
    const VARIANT empty = {0};
    check(SUCCEEDED(CoCreateInstance(&CLSID_TaskScheduler, NULL, CLSCTX_INPROC_SERVER,
        &IID_ITaskService, (void **)&service)) && service &&
        SUCCEEDED(ITaskService_Connect(service, empty, empty, empty, empty)) &&
        SUCCEEDED(ITaskService_NewTask(service, 0, &definition)) && definition,
        "create an unregistered Windows task definition");
    SpaceSid account;
    check(space_process_sid(GetCurrentProcess(), &account), "read fixture account SID");
    BSTR user = SysAllocString(L"RobloxSpaceBeta");
    const wchar_t worker[] = L"C:\\Example\\RobloxSpaceWorker.exe";
    check(user && space_task_build_definition(definition, user, worker), "build the exact production task definition");
    check(space_task_validate_definition(definition, worker, &account), "accept the task just built");
    check(!space_task_validate_definition(definition, L"C:\\Wrong\\RobloxSpaceWorker.exe", &account),
        "reject a mismatched worker executable");

    IPrincipal *principal = NULL;
    check(SUCCEEDED(ITaskDefinition_get_Principal(definition, &principal)) && principal, "read the detached principal");
    BSTR other = SysAllocString(L"FixtureUnrelatedUser");
    check(other && SUCCEEDED(IPrincipal_put_UserId(principal, other)) &&
        !space_task_validate_definition(definition, worker, &account), "reject a different account");
    check(SUCCEEDED(IPrincipal_put_UserId(principal, user)), "restore the workspace principal");
    SysFreeString(other);
    SysFreeString(user);
    check(SUCCEEDED(IPrincipal_put_RunLevel(principal, TASK_RUNLEVEL_HIGHEST)), "set an unsafe run level in memory");
    check(!space_task_validate_definition(definition, worker, &account), "reject an elevated worker task");
    check(SUCCEEDED(IPrincipal_put_RunLevel(principal, TASK_RUNLEVEL_LUA)), "restore the standard run level");
    IPrincipal_Release(principal);

    IActionCollection *actions = NULL;
    IAction *action = NULL;
    IExecAction *exec = NULL;
    BSTR wrong = SysAllocString(L"--different-arguments"), correct = SysAllocString(L"--start-monitor");
    check(wrong && correct && SUCCEEDED(ITaskDefinition_get_Actions(definition, &actions)) && actions &&
        SUCCEEDED(IActionCollection_get_Item(actions, 1, &action)) && action &&
        SUCCEEDED(IAction_QueryInterface(action, &IID_IExecAction, (void **)&exec)) && exec &&
        SUCCEEDED(IExecAction_put_Arguments(exec, wrong)), "change the command line in the detached task");
    check(!space_task_validate_definition(definition, worker, &account), "reject a different command line");
    check(SUCCEEDED(IExecAction_put_Arguments(exec, correct)), "restore the production argument");
    SysFreeString(wrong);
    SysFreeString(correct);
    IExecAction_Release(exec);
    IAction_Release(action);
    IActionCollection_Release(actions);

    ITriggerCollection *triggers = NULL;
    ITrigger *trigger = NULL;
    check(SUCCEEDED(ITaskDefinition_get_Triggers(definition, &triggers)) && triggers &&
        SUCCEEDED(ITriggerCollection_Create(triggers, TASK_TRIGGER_LOGON, &trigger)) && trigger,
        "add a logon trigger to the detached task");
    check(!space_task_validate_definition(definition, worker, &account), "reject an automatic task trigger");
    ITrigger_Release(trigger);
    ITriggerCollection_Release(triggers);
    ITaskDefinition_Release(definition);
    ITaskService_Release(service);
}

static void test_deployment(void)
{
    wchar_t temp[MAX_PATH], directory[MAX_PATH], source[MAX_PATH] = {0}, target[MAX_PATH] = {0}, stage[MAX_PATH] = {0};
    const DWORD length = GetTempPathW(MAX_PATH, temp);
    check(length && length < MAX_PATH && GetTempFileNameW(temp, L"rbt", 0, directory) &&
        DeleteFileW(directory) && CreateDirectoryW(directory, NULL), "create a temporary deployment directory");
    check(swprintf(source, MAX_PATH, L"%ls\\source.exe", directory) > 0 &&
        swprintf(target, MAX_PATH, L"%ls\\installed.exe", directory) > 0 &&
        swprintf(stage, MAX_PATH, L"%ls.native-*", target) > 0, "build isolated worker paths");
    const char v1[] = "fixture binary v1", v2[] = "fixture binary v2";
    check(space_publish(source, v1, sizeof(v1) - 1) && !space_programs_equal(source, target),
        "a missing target does not equal the source");
    check(space_install_worker(source, target) && space_programs_equal(source, target) &&
        space_install_worker(source, target), "install the worker and accept an identical copy");
    check(!space_install_worker(source, directory), "refuse to replace a directory");
    check(space_publish(source, v2, sizeof(v2) - 1) && !space_programs_equal(source, target),
        "detect a different executable");

    HANDLE locked = CreateFileW(target, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    check(locked != INVALID_HANDLE_VALUE, "lock the target against replacement");
    check(!space_install_worker(source, target), "report an atomic deployment blocked by the existing file");
    CloseHandle(locked);
    SpaceBytes old = {0};
    check(space_read_bytes(target, 128, &old) && old.data && old.size == sizeof(v1) - 1 &&
        !memcmp(old.data, v1, old.size), "preserve the old executable after a failed replacement");
    space_bytes_free(&old);
    WIN32_FIND_DATAW data;
    HANDLE search = FindFirstFileW(stage, &data);
    if (search != INVALID_HANDLE_VALUE) {
        FindClose(search);
        fail("failed deployment left a staging file");
    }
    check(space_install_worker(source, target) && space_programs_equal(source, target), "replace the worker after unlocking");
    check(DeleteFileW(target) && DeleteFileW(source) && RemoveDirectoryW(directory), "remove only the fixture files");
}

int main(void)
{
    check(SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED)), "initialize COM");
    test_definition();
    test_deployment();
    CoUninitialize();
    return EXIT_SUCCESS;
}
