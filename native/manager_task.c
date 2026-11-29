#define COBJMACROS
#include "manager_task_definition.h"

#include <sddl.h>
#include <string.h>
#include <wchar.h>

static const wchar_t task_name[] = L"Codex-RobloxSpace-Worker";
static const wchar_t worker_arguments[] = L"--start-monitor";

typedef struct { ITaskService *service; ITaskFolder *folder; } Scheduler;

static void scheduler_close(Scheduler *scheduler)
{
    if (scheduler->folder) ITaskFolder_Release(scheduler->folder);
    if (scheduler->service) ITaskService_Release(scheduler->service);
}

static DWORD scheduler_error(HRESULT result)
{
    return HRESULT_FACILITY(result) == FACILITY_WIN32 ? HRESULT_CODE(result) : ERROR_BAD_CONFIGURATION;
}

static bool scheduler_open(Scheduler *scheduler)
{
    const VARIANT empty = {0};
    BSTR root = SysAllocString(L"\\");
    HRESULT result = root ? CoCreateInstance(&CLSID_TaskScheduler, NULL,
        CLSCTX_INPROC_SERVER, &IID_ITaskService, (void **)&scheduler->service) : E_OUTOFMEMORY;
    if (SUCCEEDED(result))
        result = ITaskService_Connect(scheduler->service, empty, empty, empty, empty);
    if (SUCCEEDED(result))
        result = ITaskService_GetFolder(scheduler->service, root, &scheduler->folder);
    SysFreeString(root);
    if (FAILED(result))
        SetLastError(scheduler_error(result));
    return SUCCEEDED(result);
}

static bool find_task(const Scheduler *scheduler, IRegisteredTask **task)
{
    BSTR name = SysAllocString(task_name);
    if (!name) {
        SetLastError(ERROR_OUTOFMEMORY);
        return false;
    }
    const HRESULT result = ITaskFolder_GetTask(scheduler->folder, name, task);
    SysFreeString(name);
    if (FAILED(result))
        SetLastError(scheduler_error(result));
    return SUCCEEDED(result) || result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
}

static bool account_equals(const wchar_t *name, const SpaceSid *account)
{
    if (!name || !*name)
        return false;
    if (name[0] == L'.' && name[1] == L'\\') name += 2;
    PSID sid;
    if (ConvertStringSidToSidW(name, &sid)) {
        const bool same = EqualSid(sid, (PSID)account->bytes);
        LocalFree(sid);
        return same;
    }
    wchar_t expected[64];
    return space_wide_equal(name, L"RobloxSpaceBeta") ||
        (space_account_name(expected) && space_wide_equal(name, expected));
}

bool space_task_validate_definition(ITaskDefinition *definition, const wchar_t *worker, const SpaceSid *account)
{
    IPrincipal *principal = NULL;
    ITriggerCollection *triggers = NULL;
    IActionCollection *actions = NULL;
    IAction *action = NULL;
    IExecAction *exec = NULL;
    BSTR user = NULL, path = NULL, arguments = NULL, directory = NULL;
    LONG count;
    TASK_LOGON_TYPE logon;
    TASK_RUNLEVEL_TYPE privilege;
    const bool ok = SUCCEEDED(ITaskDefinition_get_Principal(definition, &principal)) &&
        SUCCEEDED(IPrincipal_get_UserId(principal, &user)) &&
        SUCCEEDED(IPrincipal_get_LogonType(principal, &logon)) && logon == TASK_LOGON_INTERACTIVE_TOKEN &&
        SUCCEEDED(IPrincipal_get_RunLevel(principal, &privilege)) && privilege == TASK_RUNLEVEL_LUA &&
        account_equals(user, account) &&
        SUCCEEDED(ITaskDefinition_get_Triggers(definition, &triggers)) &&
        SUCCEEDED(ITriggerCollection_get_Count(triggers, &count)) && !count &&
        SUCCEEDED(ITaskDefinition_get_Actions(definition, &actions)) &&
        SUCCEEDED(IActionCollection_get_Count(actions, &count)) && count == 1 &&
        SUCCEEDED(IActionCollection_get_Item(actions, 1, &action)) &&
        SUCCEEDED(IAction_QueryInterface(action, &IID_IExecAction, (void **)&exec)) &&
        SUCCEEDED(IExecAction_get_Path(exec, &path)) && path && space_wide_equal(path, worker) &&
        SUCCEEDED(IExecAction_get_Arguments(exec, &arguments)) && arguments && !wcscmp(arguments, worker_arguments) &&
        SUCCEEDED(IExecAction_get_WorkingDirectory(exec, &directory)) && !SysStringLen(directory);
    SysFreeString(directory);
    SysFreeString(arguments);
    SysFreeString(path);
    SysFreeString(user);
    if (exec) IExecAction_Release(exec);
    if (action) IAction_Release(action);
    if (actions) IActionCollection_Release(actions);
    if (triggers) ITriggerCollection_Release(triggers);
    if (principal) IPrincipal_Release(principal);
    if (!ok) SetLastError(ERROR_BAD_CONFIGURATION);
    return ok;
}

bool space_task_build_definition(ITaskDefinition *definition, BSTR username, const wchar_t *worker)
{
    IPrincipal *principal = NULL;
    IActionCollection *actions = NULL;
    IAction *action = NULL;
    IExecAction *exec = NULL;
    BSTR path = SysAllocString(worker), arguments = SysAllocString(worker_arguments);
    const bool ok = path && arguments && SUCCEEDED(ITaskDefinition_get_Principal(definition, &principal)) &&
        SUCCEEDED(IPrincipal_put_UserId(principal, username)) &&
        SUCCEEDED(IPrincipal_put_LogonType(principal, TASK_LOGON_INTERACTIVE_TOKEN)) &&
        SUCCEEDED(IPrincipal_put_RunLevel(principal, TASK_RUNLEVEL_LUA)) &&
        SUCCEEDED(ITaskDefinition_get_Actions(definition, &actions)) &&
        SUCCEEDED(IActionCollection_Create(actions, TASK_ACTION_EXEC, &action)) &&
        SUCCEEDED(IAction_QueryInterface(action, &IID_IExecAction, (void **)&exec)) &&
        SUCCEEDED(IExecAction_put_Path(exec, path)) && SUCCEEDED(IExecAction_put_Arguments(exec, arguments));
    if (exec) IExecAction_Release(exec);
    if (action) IAction_Release(action);
    if (actions) IActionCollection_Release(actions);
    if (principal) IPrincipal_Release(principal);
    SysFreeString(arguments);
    SysFreeString(path);
    return ok;
}

static bool configured_task(Scheduler *scheduler, const wchar_t *worker, const SpaceSid *account,
    IRegisteredTask **out)
{
    IRegisteredTask *task = NULL;
    ITaskDefinition *definition = NULL;
    ITaskSettings *settings = NULL;
    BSTR username = NULL, limit = NULL;
    bool ok = false;
    wchar_t account_name[64];
    if (!space_account_name(account_name) || !(username = SysAllocString(account_name)) ||
        !find_task(scheduler, &task))
        goto finish;
    if (task) {
        if (FAILED(IRegisteredTask_get_Definition(task, &definition)) ||
            !space_task_validate_definition(definition, worker, account)) {
            if (definition) { ITaskDefinition_Release(definition); definition = NULL; }
            IRegisteredTask_Release(task);
            task = NULL;
            BSTR stale = SysAllocString(task_name);
            const HRESULT deleted = stale ? ITaskFolder_DeleteTask(scheduler->folder, stale, 0) : E_OUTOFMEMORY;
            SysFreeString(stale);
            if (FAILED(deleted))
                goto finish;
        }
    }
    if (!task && (FAILED(ITaskService_NewTask(scheduler->service, 0, &definition)) ||
        !space_task_build_definition(definition, username, worker))) {
        goto finish;
    }
    VARIANT_BOOL disallow, stop, enabled, demand;
    if (FAILED(ITaskDefinition_get_Settings(definition, &settings)) ||
        FAILED(ITaskSettings_get_DisallowStartIfOnBatteries(settings, &disallow)) ||
        FAILED(ITaskSettings_get_StopIfGoingOnBatteries(settings, &stop)) ||
        FAILED(ITaskSettings_get_Enabled(settings, &enabled)) ||
        FAILED(ITaskSettings_get_AllowDemandStart(settings, &demand)) ||
        FAILED(ITaskSettings_get_ExecutionTimeLimit(settings, &limit)))
        goto finish;
    if (!task || disallow != VARIANT_FALSE || stop != VARIANT_FALSE || enabled != VARIANT_TRUE ||
        demand != VARIANT_TRUE || !limit || wcscmp(limit, L"PT0S")) {
        const LONG mode = task ? TASK_UPDATE : TASK_CREATE;
        if (task) IRegisteredTask_Release(task);
        task = NULL;
        BSTR name = SysAllocString(task_name), unlimited = SysAllocString(L"PT0S");
        VARIANT user, empty = {0};
        VariantInit(&user);
        V_VT(&user) = VT_BSTR;
        V_BSTR(&user) = username;
        const bool updated = name && unlimited &&
            SUCCEEDED(ITaskSettings_put_DisallowStartIfOnBatteries(settings, VARIANT_FALSE)) &&
            SUCCEEDED(ITaskSettings_put_StopIfGoingOnBatteries(settings, VARIANT_FALSE)) &&
            SUCCEEDED(ITaskSettings_put_Enabled(settings, VARIANT_TRUE)) &&
            SUCCEEDED(ITaskSettings_put_AllowDemandStart(settings, VARIANT_TRUE)) &&
            SUCCEEDED(ITaskSettings_put_ExecutionTimeLimit(settings, unlimited)) &&
            SUCCEEDED(ITaskFolder_RegisterTaskDefinition(scheduler->folder, name, definition,
                mode, user, empty, TASK_LOGON_INTERACTIVE_TOKEN, empty, &task));
        SysFreeString(unlimited);
        SysFreeString(name);
        if (!updated)
            goto finish;
    }
    *out = task;
    task = NULL;
    ok = true;
finish:
    if (settings) ITaskSettings_Release(settings);
    if (definition) ITaskDefinition_Release(definition);
    if (task) IRegisteredTask_Release(task);
    SysFreeString(limit);
    SysFreeString(username);
    return ok;
}

bool space_task_configured(const wchar_t *worker, const SpaceSid *account)
{
    Scheduler scheduler = {0};
    IRegisteredTask *task = NULL;
    ITaskDefinition *definition = NULL;
    DWORD error = ERROR_SUCCESS;
    if (!scheduler_open(&scheduler))
        error = GetLastError();
    else if (!find_task(&scheduler, &task))
        error = GetLastError();
    else if (!task)
        error = ERROR_FILE_NOT_FOUND;
    else {
        const HRESULT result = IRegisteredTask_get_Definition(task, &definition);
        if (FAILED(result))
            error = scheduler_error(result);
        else if (!space_task_validate_definition(definition, worker, account))
            error = ERROR_BAD_CONFIGURATION;
    }
    if (definition) ITaskDefinition_Release(definition);
    if (task) IRegisteredTask_Release(task);
    scheduler_close(&scheduler);
    SetLastError(error);
    return !error;
}

bool space_task_configure(const wchar_t *worker, const SpaceSid *account)
{
    Scheduler scheduler = {0};
    IRegisteredTask *task = NULL;
    const bool ok = scheduler_open(&scheduler) && configured_task(&scheduler, worker, account, &task);
    if (task) IRegisteredTask_Release(task);
    scheduler_close(&scheduler);
    return ok;
}

bool space_task_start(const wchar_t *worker, DWORD session, const SpaceSid *account)
{
    DWORD local;
    if (!session || session == WTSGetActiveConsoleSessionId() ||
        !ProcessIdToSessionId(GetCurrentProcessId(), &local) || session == local) {
        SetLastError(ERROR_ACCESS_DENIED);
        return false;
    }
    Scheduler scheduler = {0};
    IRegisteredTask *task = NULL;
    IRunningTask *running = NULL;
    const VARIANT empty = {0};
    const bool ok = scheduler_open(&scheduler) && configured_task(&scheduler, worker, account, &task) &&
        SUCCEEDED(IRegisteredTask_RunEx(task, empty, TASK_RUN_USE_SESSION_ID, (LONG)session, NULL, &running));
    if (running) IRunningTask_Release(running);
    if (task) IRegisteredTask_Release(task);
    scheduler_close(&scheduler);
    return ok;
}

bool space_task_stop(const wchar_t *worker, const SpaceSid *account)
{
    Scheduler scheduler = {0};
    IRegisteredTask *task = NULL;
    ITaskDefinition *definition = NULL;
    bool ok = scheduler_open(&scheduler) && find_task(&scheduler, &task);
    if (ok && task) {
        ok = SUCCEEDED(IRegisteredTask_get_Definition(task, &definition)) &&
            space_task_validate_definition(definition, worker, account);
        if (ok) {
            const HRESULT result = IRegisteredTask_Stop(task, 0);
            ok = SUCCEEDED(result) || result == SCHED_E_TASK_NOT_RUNNING;
        }
    }
    if (definition) ITaskDefinition_Release(definition);
    if (task) IRegisteredTask_Release(task);
    scheduler_close(&scheduler);
    return ok;
}

static bool regular_file(const wchar_t *file)
{
    const DWORD attrs = GetFileAttributesW(file);
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
}

bool space_programs_equal(const wchar_t *first, const wchar_t *second)
{
    if (!regular_file(first) || !regular_file(second))
        return false;
    SpaceBytes a = {0}, b = {0};
    const size_t max_executable = 32 * 1024 * 1024;
    const bool same = space_read_bytes(first, max_executable, &a) &&
        space_read_bytes(second, max_executable, &b) && a.size == b.size && !memcmp(a.data, b.data, a.size);
    space_bytes_free(&a);
    space_bytes_free(&b);
    return same;
}

bool space_install_worker(const wchar_t *source, const wchar_t *destination)
{
    if (!regular_file(source))
        return false;
    const DWORD attrs = GetFileAttributesW(destination);
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        return false;
    if (space_programs_equal(source, destination))
        return true;
    SpacePath staging;
    char id[SPACE_ID_CAPACITY];
    if (!space_new_id(id) || swprintf(staging.text, SPACE_PATH_CAPACITY, L"%ls.native-%hs", destination, id) < 0)
        return false;
    if (!CopyFileW(source, staging.text, TRUE))
        return false;
    const bool ok = space_programs_equal(source, staging.text) &&
        MoveFileExW(staging.text, destination, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ok)
        DeleteFileW(staging.text);
    return ok;
}
