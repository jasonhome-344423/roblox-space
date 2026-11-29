#include "mobile_alerts.h"
#include "space_json.h"

#include <bcrypt.h>
#include <wincrypt.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static char entropy[] = "RobloxSpaceBeta-mobile-v1";
static const size_t max_settings = 65536;

static bool digit(char ch) { return ch >= '0' && ch <= '9'; }
static bool key_char(char ch)
{
    return digit(ch) || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '-' || ch == '_';
}

bool space_bot_token(const char *text)
{
    const char *colon = strchr(text, ':');
    if (!colon || colon - text < 5 || colon - text > 32 || strlen(colon + 1) < 20 || strlen(colon + 1) > 150)
        return false;
    for (const char *p = text; p < colon; ++p) if (!digit(*p)) return false;
    for (const char *p = colon + 1; *p; ++p) if (!key_char(*p)) return false;
    return true;
}

bool space_chat_id(const char *text)
{
    if (!*text || strlen(text) > 19)
        return false;
    uint64_t id = 0;
    for (; *text; ++text) {
        if (!digit(*text)) return false;
        const unsigned d = (unsigned)(*text - '0');
        if (id > ((uint64_t)INT64_MAX - d) / 10) return false;
        id = id * 10 + d;
    }
    return id != 0;
}

const char *space_check_id(const char *url)
{
    const char prefix[] = "https://hc-ping.com/";
    if (_strnicmp(url, prefix, sizeof(prefix) - 1))
        return NULL;
    const char *id = url + sizeof(prefix) - 1;
    if (!space_valid_id(id))
        return NULL;
    for (const char *p = id; *p; ++p)
        if (*p >= 'A' && *p <= 'F') return NULL;
    return id;
}

static bool valid_cloud(const SpaceMobileSettings *settings)
{
    const size_t length = strlen(settings->cloud_key);
    if (!space_check_id(settings->ping_url) || length < 20 || length > 200)
        return false;
    for (const char *p = settings->cloud_key; *p; ++p)
        if (!key_char(*p) && *p != '.') return false;
    return true;
}

void space_mobile_normalize(SpaceMobileSettings *settings)
{
    if (space_bot_token(settings->token) && space_chat_id(settings->chat)) {
        settings->phone = true;
        if (valid_cloud(settings))
            settings->cloud = true;
    }
}

bool space_mobile_valid(const SpaceMobileSettings *settings)
{
    return (!settings->phone || (space_bot_token(settings->token) && space_chat_id(settings->chat))) &&
        (!settings->cloud || (settings->phone && valid_cloud(settings)));
}

static HANDLE lock_settings(const wchar_t *path)
{
    SpacePath full, upper;
    const DWORD length = GetFullPathNameW(path, SPACE_PATH_CAPACITY, full.text, NULL);
    if (!length || length >= SPACE_PATH_CAPACITY ||
        !LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, full.text, -1,
            upper.text, SPACE_PATH_CAPACITY, NULL, NULL, 0))
        return NULL;
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, upper.text, -1, NULL, 0, NULL, NULL);
    char *bytes = size > 0 ? malloc((size_t)size) : NULL;
    if (!bytes)
        return NULL;
    BCRYPT_ALG_HANDLE algorithm = NULL;
    UCHAR digest[32];
    const bool hashed = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, upper.text, -1, bytes, size, NULL, NULL) &&
        BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, NULL, 0) >= 0 &&
        BCryptHash(algorithm, NULL, 0, (PUCHAR)bytes, (ULONG)(size - 1), digest, sizeof(digest)) >= 0;
    if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    free(bytes);
    if (!hashed)
        return NULL;
    const wchar_t hex[] = L"0123456789ABCDEF";
    wchar_t name[128] = L"Global\\RobloxSpaceSettings-";
    size_t offset = wcslen(name);
    for (size_t i = 0; i < sizeof(digest); ++i) {
        name[offset++] = hex[digest[i] >> 4];
        name[offset++] = hex[digest[i] & 15];
    }
    name[offset] = L'\0';
    HANDLE mutex = CreateMutexW(NULL, FALSE, name);
    if (!mutex)
        return NULL;
    const DWORD wait = WaitForSingleObject(mutex, 3000);
    if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED)
        return mutex;
    CloseHandle(mutex);
    return NULL;
}

static bool no_file(void)
{
    const DWORD reason = GetLastError();
    return reason == ERROR_FILE_NOT_FOUND || reason == ERROR_PATH_NOT_FOUND;
}

static void clear_blob(DATA_BLOB *blob)
{
    if (blob->pbData) {
        SecureZeroMemory(blob->pbData, blob->cbData);
        LocalFree(blob->pbData);
    }
}

static DATA_BLOB settings_entropy(void)
{
    return (DATA_BLOB){ sizeof(entropy) - 1, (BYTE *)entropy };
}

bool space_mobile_load(const wchar_t *path, SpaceMobileSettings *out)
{
    HANDLE mutex = lock_settings(path);
    if (!mutex)
        return false;
    bool ok = false;
    SpaceBytes encoded = {0};
    SpaceMobileSettings settings = {0};
    DATA_BLOB clear = {0};
    BYTE *cipher = NULL;
    SpaceJson *json = NULL;
    const DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_STRICT;
    if (!space_read_state(path, max_settings, &encoded)) {
        SpacePath backup;
        if (!no_file() || swprintf(backup.text, SPACE_PATH_CAPACITY, L"%ls.settings-backup", path) < 0)
            goto finish;
        if (!space_read_state(backup.text, max_settings, &encoded)) {
            ok = no_file();
            goto finish;
        }
    }
    DWORD bytes = 0;
    if (!CryptStringToBinaryA(encoded.data, (DWORD)encoded.size, flags, NULL, &bytes, NULL, NULL) || !bytes ||
        !(cipher = malloc(bytes)) ||
        !CryptStringToBinaryA(encoded.data, (DWORD)encoded.size, flags, cipher, &bytes, NULL, NULL))
        goto finish;
    DATA_BLOB secret = { bytes, cipher }, optional_entropy = settings_entropy();
    if (!CryptUnprotectData(&secret, NULL, &optional_entropy, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &clear))
        goto finish;
    json = space_json_parse((const char *)clear.pbData, clear.cbData);
    if (!json || !space_json_text(json, L"Token", settings.token, sizeof(settings.token)) ||
        !space_json_text(json, L"ChatId", settings.chat, sizeof(settings.chat)) ||
        !space_json_text(json, L"PingUrl", settings.ping_url, sizeof(settings.ping_url)) ||
        !space_json_text(json, L"CloudKey", settings.cloud_key, sizeof(settings.cloud_key)) ||
        !space_json_bool(json, L"Enabled", false, &settings.phone) ||
        !space_json_bool(json, L"CloudEnabled", false, &settings.cloud))
        goto finish;
    space_mobile_normalize(&settings);
    ok = space_mobile_valid(&settings);
finish:
    if (ok) *out = settings;
    SecureZeroMemory(&settings, sizeof(settings));
    space_json_free(json);
    clear_blob(&clear);
    free(cipher);
    space_bytes_free(&encoded);
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return ok;
}

bool space_mobile_save(const wchar_t *path, const SpaceMobileSettings *input)
{
    SpaceMobileSettings settings = *input;
    space_mobile_normalize(&settings);
    SpaceJson *json = space_mobile_valid(&settings) ? space_json_create() : NULL;
    SpaceBytes text = {0};
    const bool serialized = json && space_json_set_text(json, L"Token", settings.token) &&
        space_json_set_text(json, L"ChatId", settings.chat) && space_json_set_text(json, L"PingUrl", settings.ping_url) &&
        space_json_set_text(json, L"CloudKey", settings.cloud_key) && space_json_set_bool(json, L"Enabled", settings.phone) &&
        space_json_set_bool(json, L"CloudEnabled", settings.cloud) && space_json_serialize(json, &text);
    SecureZeroMemory(&settings, sizeof(settings));
    space_json_free(json);
    if (!serialized)
        return false;
    DATA_BLOB plain = { (DWORD)text.size, (BYTE *)text.data }, encrypted = {0}, optional_entropy = settings_entropy();
    const bool protected = CryptProtectData(&plain, NULL, &optional_entropy, NULL, NULL,
        CRYPTPROTECT_UI_FORBIDDEN, &encrypted);
    SecureZeroMemory(text.data, text.size);
    space_bytes_free(&text);
    const DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
    DWORD encoded_size = 0;
    bool ok = false;
    if (protected && CryptBinaryToStringA(encrypted.pbData, encrypted.cbData, flags, NULL, &encoded_size)) {
        char *encoded = malloc(encoded_size);
        if (encoded && CryptBinaryToStringA(encrypted.pbData, encrypted.cbData, flags, encoded, &encoded_size)) {
            HANDLE mutex = lock_settings(path);
            if (mutex) {
                const DWORD attrs = GetFileAttributesW(path);
                const bool safe = attrs == INVALID_FILE_ATTRIBUTES ? no_file() :
                    !(attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
                ok = safe && space_publish(path, encoded, strlen(encoded));
                ReleaseMutex(mutex);
                CloseHandle(mutex);
            }
        }
        free(encoded);
    }
    clear_blob(&encrypted);
    return ok;
}
