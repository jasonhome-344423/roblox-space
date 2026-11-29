#define COBJMACROS
#include <winsock2.h>
#include <ws2tcpip.h>
#include "manager_platform.h"

#include <sddl.h>
#include <stdlib.h>
#include <wbemidl.h>
#include <wchar.h>
#include <wtsapi32.h>

static const wchar_t instance_key[] = L"SOFTWARE\\Duo\\Instances\\RobloxBeta";

static bool error(DWORD code)
{
    SetLastError(code);
    return false;
}

static bool registry_open(const wchar_t *path, REGSAM access, HKEY *key)
{
    const LSTATUS status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, access | KEY_WOW64_64KEY, key);
    return status == ERROR_SUCCESS || error((DWORD)status);
}

static bool registry_dword(HKEY key, const wchar_t *name, DWORD *value)
{
    DWORD length = sizeof(*value);
    const LSTATUS status = RegGetValueW(key, NULL, name, RRF_RT_REG_DWORD, NULL, value, &length);
    return status == ERROR_SUCCESS || error((DWORD)status);
}

static IWbemServices *open_wmi(const wchar_t *name)
{
    IWbemServices *services = NULL;
    IWbemLocator *locator = NULL;
    BSTR scope = SysAllocString(name);
    if (!scope)
        return NULL;
    if (SUCCEEDED(CoCreateInstance(&CLSID_WbemLocator, NULL, CLSCTX_INPROC_SERVER,
        &IID_IWbemLocator, (void **)&locator)) &&
        SUCCEEDED(IWbemLocator_ConnectServer(locator, scope, NULL, NULL, NULL, 0, NULL, NULL, &services))) {
        if (FAILED(CoSetProxyBlanket((IUnknown *)services, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, NULL,
            RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE))) {
            IWbemServices_Release(services);
            services = NULL;
        }
    }
    if (locator) IWbemLocator_Release(locator);
    SysFreeString(scope);
    return services;
}

static bool number_is(const VARIANT *value, DWORD expected)
{
    return (V_VT(value) == VT_I4 && (DWORD)V_I4(value) == expected) ||
        (V_VT(value) == VT_UI4 && V_UI4(value) == expected);
}

static bool wmi_read(IWbemClassObject *item, const wchar_t *name, VARIANT *value)
{
    return SUCCEEDED(VariantClear(value)) && SUCCEEDED(IWbemClassObject_Get(item, name, 0, value, NULL, NULL));
}

bool space_account_name(wchar_t name[64])
{
    wchar_t machine[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD length = sizeof(machine) / sizeof(machine[0]);
    return GetComputerNameW(machine, &length) && swprintf(name, 64, L"%ls\\RobloxSpaceBeta", machine) >= 0;
}

bool space_account_sid(SpaceSid *account)
{
    wchar_t name[64], domain[256];
    DWORD sid_length = sizeof(account->bytes), domain_length = sizeof(domain) / sizeof(domain[0]);
    SID_NAME_USE type;
    return space_account_name(name) && LookupAccountNameW(NULL, name, account->bytes, &sid_length,
        domain, &domain_length, &type) && type == SidTypeUser && IsValidSid(account->bytes);
}

bool space_memory_integrity(void)
{
    IWbemServices *services = open_wmi(L"ROOT\\Microsoft\\Windows\\DeviceGuard");
    if (!services)
        return false;
    BSTR language = SysAllocString(L"WQL");
    BSTR query = SysAllocString(L"SELECT SecurityServicesRunning FROM Win32_DeviceGuard");
    IEnumWbemClassObject *records = NULL;
    IWbemClassObject *item = NULL;
    VARIANT running;
    VariantInit(&running);
    bool enabled = false;
    ULONG count = 0;
    if (!language || !query ||
        FAILED(IWbemServices_ExecQuery(services, language, query,
            WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, NULL, &records)) ||
        FAILED(IEnumWbemClassObject_Next(records, 5000, 1, &item, &count)) || !count ||
        !wmi_read(item, L"SecurityServicesRunning", &running))
        goto finish;
    if (V_VT(&running) != (VT_ARRAY | VT_I4) && V_VT(&running) != (VT_ARRAY | VT_UI4))
        goto finish;
    SAFEARRAY *array = V_ARRAY(&running);
    LONG lower, upper;
    if (!array || SafeArrayGetDim(array) != 1 || FAILED(SafeArrayGetLBound(array, 1, &lower)) ||
        FAILED(SafeArrayGetUBound(array, 1, &upper)))
        goto finish;
    for (LONG i = lower; i <= upper; ++i) {
        ULONG service = 0;
        if (SUCCEEDED(SafeArrayGetElement(array, &i, &service)) && service == 2) {
            enabled = true;
            break;
        }
    }
finish:
    VariantClear(&running);
    if (item) IWbemClassObject_Release(item);
    if (records) IEnumWbemClassObject_Release(records);
    SysFreeString(query);
    SysFreeString(language);
    IWbemServices_Release(services);
    return enabled;
}

bool space_is_elevated(void)
{
    HANDLE token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    TOKEN_ELEVATION elevation;
    DWORD bytes;
    const bool elevated = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &bytes) &&
        elevation.TokenIsElevated;
    CloseHandle(token);
    return elevated;
}

bool space_process_image(HANDLE process, SpacePath *path)
{
    DWORD length = SPACE_PATH_CAPACITY;
    path->text[0] = L'\0';
    return QueryFullProcessImageNameW(process, 0, path->text, &length) && length;
}

bool space_process_sid(HANDLE process, SpaceSid *sid)
{
    HANDLE token;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token))
        return false;
    union { TOKEN_USER alignment; BYTE bytes[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]; } data;
    DWORD count;
    const bool ok = GetTokenInformation(token, TokenUser, data.bytes, sizeof(data.bytes), &count) &&
        CopySid(sizeof(sid->bytes), sid->bytes, data.alignment.User.Sid);
    CloseHandle(token);
    return ok;
}

bool space_process_has_user(HANDLE process, const SpaceSid *account)
{
    SpaceSid actual;
    return space_process_sid(process, &actual) && EqualSid(actual.bytes, (PSID)account->bytes);
}

static bool verify_wmi(DWORD pid, DWORD session, const wchar_t *image, const SpaceSid *account)
{
    IWbemServices *services = open_wmi(L"ROOT\\CIMV2");
    if (!services)
        return false;
    wchar_t path[64];
    swprintf(path, sizeof(path) / sizeof(path[0]), L"Win32_Process.Handle=\"%lu\"", pid);
    BSTR object_path = SysAllocString(path), method = SysAllocString(L"GetOwnerSid");
    IWbemClassObject *record = NULL, *owner = NULL;
    VARIANT data;
    VariantInit(&data);
    PSID sid = NULL;
    const bool ok = object_path && method &&
        SUCCEEDED(IWbemServices_GetObject(services, object_path, 0, NULL, &record, NULL)) &&
        wmi_read(record, L"SessionId", &data) && number_is(&data, session) &&
        wmi_read(record, L"ExecutablePath", &data) && V_VT(&data) == VT_BSTR && V_BSTR(&data) &&
        space_wide_equal(V_BSTR(&data), image) &&
        SUCCEEDED(IWbemServices_ExecMethod(services, object_path, method, 0, NULL, NULL, &owner, NULL)) &&
        wmi_read(owner, L"ReturnValue", &data) && number_is(&data, 0) &&
        wmi_read(owner, L"Sid", &data) && V_VT(&data) == VT_BSTR && V_BSTR(&data) &&
        ConvertStringSidToSidW(V_BSTR(&data), &sid) && EqualSid(sid, (PSID)account->bytes);
    if (sid) LocalFree(sid);
    VariantClear(&data);
    if (owner) IWbemClassObject_Release(owner);
    if (record) IWbemClassObject_Release(record);
    SysFreeString(method);
    SysFreeString(object_path);
    IWbemServices_Release(services);
    return ok;
}

bool space_verify_process(DWORD pid, DWORD session, const wchar_t *image, const SpaceSid *account)
{
    if (!pid || !session || !*image || !IsValidSid((PSID)account->bytes))
        return false;
    DWORD actual_session;
    const bool have_session = ProcessIdToSessionId(pid, &actual_session);
    if (have_session && actual_session != session)
        return false;
    HANDLE process = have_session ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : NULL;
    if (process) {
        SpacePath actual_image;
        SpaceSid actual_account;
        const bool have_image = space_process_image(process, &actual_image);
        const bool have_account = space_process_sid(process, &actual_account);
        CloseHandle(process);
        if ((have_image && !space_wide_equal(actual_image.text, image)) ||
            (have_account && !EqualSid(actual_account.bytes, (PSID)account->bytes)))
            return false;
        if (have_image && have_account)
            return true;
    }
    return verify_wmi(pid, session, image, account);
}

static bool safe_session(DWORD session)
{
    DWORD current = 0;
    return session && session != WTSGetActiveConsoleSessionId() &&
        ProcessIdToSessionId(GetCurrentProcessId(), &current) && session != current;
}

bool space_each_workspace_process(DWORD session, const wchar_t *const *images, size_t count,
    const SpaceSid *account, SpaceProcessVisitor visit, void *context)
{
    if (!safe_session(session) || !IsValidSid((PSID)account->bytes))
        return error(ERROR_ACCESS_DENIED);
    WTS_PROCESS_INFOW *records = NULL;
    DWORD length;
    if (!WTSEnumerateProcessesW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &records, &length))
        return false;
    for (DWORD i = 0; i < length; ++i) {
        WTS_PROCESS_INFOW *record = records + i;
        if (record->SessionId != session || !record->ProcessId || !record->pUserSid ||
            !record->pProcessName || !EqualSid(record->pUserSid, (PSID)account->bytes))
            continue;
        bool stop = false;
        for (size_t j = 0; j < count; ++j) {
            if (space_wide_equal(record->pProcessName, images[j])) {
                stop = !visit(context, record->ProcessId);
                break;
            }
        }
        if (stop)
            break;
    }
    WTSFreeMemory(records);
    return true;
}

bool space_duo_open(SpaceDuo *duo, bool control)
{
    if (!space_known_folder(&duo->root, &FOLDERID_ProgramFiles) ||
        !space_path_join(&duo->root, duo->root.text, L"Duo"))
        return false;
    duo->connection = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!duo->connection)
        return false;
    DWORD access = SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS;
    if (control) access |= SERVICE_START | SERVICE_STOP;
    duo->service = OpenServiceW(duo->connection, L"DuoService", access);
    if (!duo->service) {
        const DWORD code = GetLastError();
        space_duo_close(duo);
        return error(code);
    }
    return true;
}

void space_duo_close(SpaceDuo *duo)
{
    if (duo->service) CloseServiceHandle(duo->service);
    if (duo->connection) CloseServiceHandle(duo->connection);
    duo->service = NULL;
    duo->connection = NULL;
}

static bool service_image_valid(const SpaceDuo *duo)
{
    DWORD size = 0;
    if (QueryServiceConfigW(duo->service, NULL, 0, &size) ||
        GetLastError() != ERROR_INSUFFICIENT_BUFFER || size < sizeof(QUERY_SERVICE_CONFIGW))
        return false;
    QUERY_SERVICE_CONFIGW *config = malloc(size);
    if (!config)
        return error(ERROR_OUTOFMEMORY);
    bool valid = false;
    if (QueryServiceConfigW(duo->service, config, size, &size)) {
        SpacePath expected;
        wchar_t *image = config->lpBinaryPathName;
        size_t length = wcslen(image);
        if (length >= 2 && image[0] == L'"' && image[length - 1] == L'"') {
            image[length - 1] = L'\0';
            ++image;
        }
        valid = space_path_join(&expected, duo->root.text, L"Duo.exe") &&
            space_wide_equal(image, expected.text);
    }
    free(config);
    return valid || error(ERROR_BAD_CONFIGURATION);
}

static bool other_workspaces_off(void)
{
    const wchar_t path[] = L"SOFTWARE\\Duo\\Instances";
    HKEY instances;
    if (!registry_open(path, KEY_READ, &instances))
        return false;
    bool ok = false;
    for (DWORD index = 0; ; ++index) {
        wchar_t name[256];
        DWORD size = sizeof(name) / sizeof(name[0]);
        const LSTATUS status = RegEnumKeyExW(instances, index, name, &size, NULL, NULL, NULL, NULL);
        if (status == ERROR_NO_MORE_ITEMS) {
            ok = true;
            break;
        }
        if (status != ERROR_SUCCESS) {
            SetLastError((DWORD)status);
            break;
        }
        if (space_wide_equal(name, L"RobloxBeta"))
            continue;
        HKEY other;
        const LSTATUS result = RegOpenKeyExW(instances, name, 0, KEY_READ | KEY_WOW64_64KEY, &other);
        if (result != ERROR_SUCCESS) {
            SetLastError((DWORD)result);
            break;
        }
        DWORD enabled;
        const bool allowed = registry_dword(other, L"Enabled", &enabled) && enabled == 0;
        RegCloseKey(other);
        if (!allowed) {
            SetLastError(ERROR_BUSY);
            break;
        }
    }
    RegCloseKey(instances);
    return ok;
}

bool space_duo_check(const SpaceDuo *duo)
{
    HKEY key;
    if (!service_image_valid(duo) || !registry_open(L"SOFTWARE\\Duo", KEY_READ, &key))
        return false;
    DWORD patch;
    const bool safe = registry_dword(key, L"EnableProcessPatching", &patch) && !patch;
    RegCloseKey(key);
    if (!safe)
        return error(ERROR_ACCESS_DISABLED_BY_POLICY);
    if (!other_workspaces_off() || !registry_open(instance_key, KEY_READ, &key))
        return false;
    DWORD sandboxed, port;
    wchar_t user[2048], expected[64];
    DWORD length = sizeof(user);
    const bool compatible = registry_dword(key, L"Sandboxed", &sandboxed) && !sandboxed &&
        registry_dword(key, L"Port", &port) && port == 62461 &&
        RegGetValueW(key, NULL, L"UserName", RRF_RT_REG_SZ, NULL, user, &length) == ERROR_SUCCESS &&
        (space_wide_equal(user, L"RobloxSpaceBeta") || space_wide_equal(user, L".\\RobloxSpaceBeta") ||
         (space_account_name(expected) && space_wide_equal(user, expected)));
    RegCloseKey(key);
    return compatible || error(ERROR_BAD_CONFIGURATION);
}

bool space_duo_enable(void)
{
    HKEY key;
    if (!registry_open(instance_key, KEY_READ | KEY_SET_VALUE, &key))
        return false;
    DWORD value;
    bool ok = registry_dword(key, L"Enabled", &value);
    if (ok && value != 1) {
        value = 1;
        const LSTATUS status = RegSetValueExW(key, L"Enabled", 0, REG_DWORD, (const BYTE *)&value, sizeof(value));
        ok = status == ERROR_SUCCESS || error((DWORD)status);
    }
    RegCloseKey(key);
    return ok;
}

DWORD space_duo_state(const SpaceDuo *duo)
{
    SERVICE_STATUS status;
    return QueryServiceStatus(duo->service, &status) ? status.dwCurrentState : 0;
}

static bool wait_service(const SpaceDuo *duo, DWORD desired)
{
    const uint64_t deadline = GetTickCount64() + 20000;
    do {
        const DWORD state = space_duo_state(duo);
        if (!state || state == desired)
            return state == desired;
        Sleep(150);
    } while (GetTickCount64() < deadline);
    return error(ERROR_TIMEOUT);
}

bool space_duo_start(const SpaceDuo *duo)
{
    DWORD state = space_duo_state(duo);
    if (!state) return false;
    if (state == SERVICE_STOP_PENDING) {
        if (!wait_service(duo, SERVICE_STOPPED)) return false;
        state = SERVICE_STOPPED;
    }
    return state != SERVICE_STOPPED || StartServiceW(duo->service, 0, NULL) ||
        GetLastError() == ERROR_SERVICE_ALREADY_RUNNING;
}

bool space_duo_stop(const SpaceDuo *duo)
{
    const DWORD state = space_duo_state(duo);
    if (!state || state == SERVICE_STOPPED)
        return state == SERVICE_STOPPED;
    SERVICE_STATUS status;
    if (state != SERVICE_STOP_PENDING && !ControlService(duo->service, SERVICE_CONTROL_STOP, &status) &&
        GetLastError() != ERROR_SERVICE_NOT_ACTIVE)
        return false;
    return wait_service(duo, SERVICE_STOPPED);
}

typedef struct {
    const wchar_t *path;
    const SpaceSid *account;
    DWORD session;
    unsigned matches;
} DesktopSearch;

static bool verify_shell(void *context, DWORD pid)
{
    DesktopSearch *check = context;
    if (space_verify_process(pid, check->session, check->path, check->account))
        ++check->matches;
    return check->matches < 2;
}

bool space_duo_verify_desktop(DWORD session, const SpaceSid *account)
{
    SpacePath explorer;
    if (!safe_session(session) || !space_known_folder(&explorer, &FOLDERID_Windows) ||
        !space_path_join(&explorer, explorer.text, L"explorer.exe"))
        return false;
    DesktopSearch check = { explorer.text, account, session, 0 };
    return space_each_process(L"explorer.exe", NULL, verify_shell, &check) && check.matches == 1;
}

typedef struct {
    const wchar_t *image;
    const SpaceSid *account;
    DWORD host_session, session;
    bool starting, failed;
} StreamSearch;

static bool find_stream(void *context, DWORD pid)
{
    StreamSearch *search = context;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return true;
    SpacePath image;
    const bool matching = space_process_image(process, &image) && space_wide_equal(image.text, search->image);
    CloseHandle(process);
    if (!matching)
        return true;
    DWORD session;
    if (!ProcessIdToSessionId(pid, &session) || !safe_session(session) || session == search->host_session) {
        search->failed = true;
        return false;
    }
    if (!space_duo_verify_desktop(session, search->account)) {
        search->failed = !search->starting;
        return !search->failed;
    }
    if (search->session) {
        search->failed = true;
        return false;
    }
    search->session = session;
    return true;
}

bool space_duo_find_workspace(const SpaceDuo *duo, DWORD host_session, const SpaceSid *account,
    bool starting, DWORD *session)
{
    SpacePath path;
    if (!space_path_join(&path, duo->root.text, L"sunshine.exe"))
        return false;
    StreamSearch stream = { .image = path.text, .account = account, .host_session = host_session, .starting = starting };
    if (!space_each_process(L"sunshine.exe", NULL, find_stream, &stream))
        return false;
    if (stream.failed)
        return error(ERROR_ACCESS_DENIED);
    *session = stream.session;
    return true;
}

typedef struct { const wchar_t *image; DWORD session; bool check_session; bool failed; } Cleanup;

static bool close_duo_process(void *context, DWORD pid)
{
    Cleanup *cleanup = context;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
    if (!process)
        return true;
    SpacePath actual;
    if (space_process_image(process, &actual) && space_wide_equal(actual.text, cleanup->image)) {
        DWORD session;
        const bool owned = !cleanup->check_session || (cleanup->session && safe_session(cleanup->session) &&
            ProcessIdToSessionId(pid, &session) && session == cleanup->session);
        if (!owned) cleanup->failed = true;
        else if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) {
            TerminateProcess(process, 0);
            cleanup->failed = WaitForSingleObject(process, 1500) != WAIT_OBJECT_0;
        }
    }
    CloseHandle(process);
    return !cleanup->failed;
}

bool space_duo_close_residual(const SpaceDuo *duo, DWORD session)
{
    static const wchar_t *const images[] = { L"Duo.exe", L"DuoRdp.exe", L"DuoManager.exe", L"sunshine.exe" };
    SpacePath path;
    for (size_t i = 0; i < sizeof(images) / sizeof(images[0]); ++i) {
        if (!space_path_join(&path, duo->root.text, images[i]))
            return false;
        Cleanup cleanup = { path.text, session, space_wide_equal(images[i], L"sunshine.exe"), false };
        if (!space_each_process(images[i], NULL, close_duo_process, &cleanup))
            return false;
        if (cleanup.failed)
            return error(ERROR_ACCESS_DENIED);
    }
    return true;
}

bool space_stream_ready(void)
{
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data))
        return false;
    const SOCKET client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    bool ready = false;
    if (client != INVALID_SOCKET) {
        u_long nonblocking = 1;
        struct sockaddr_in address = {0};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = htons(62461);
        if (!ioctlsocket(client, FIONBIO, &nonblocking)) {
            if (!connect(client, (struct sockaddr *)&address, sizeof(address))) {
                ready = true;
            } else if (WSAGetLastError() == WSAEWOULDBLOCK) {
                WSAPOLLFD entry = { client, POLLWRNORM, 0 };
                int code, length = sizeof(code);
                ready = WSAPoll(&entry, 1, 150) == 1 &&
                    !getsockopt(client, SOL_SOCKET, SO_ERROR, (char *)&code, &length) && !code;
            }
        }
        closesocket(client);
    }
    WSACleanup();
    return ready;
}
