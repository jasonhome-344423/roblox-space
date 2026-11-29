#include "install_deployment.h"
#include "space_json.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

bool space_path_within(const wchar_t *child, const wchar_t *root)
{
    const size_t n = wcslen(root), length = wcslen(child);
    return n && length >= n && CompareStringOrdinal(child, (int)n, root, (int)n, TRUE) == CSTR_EQUAL &&
        (length == n || child[n] == L'\\' || root[n - 1] == L'\\');
}

bool space_install_directory(const wchar_t *requested, SpacePath *out)
{
    const DWORD length = GetFullPathNameW(requested, SPACE_PATH_CAPACITY, out->text, NULL);
    if (length < 4 || length >= MAX_PATH - 40 || out->text[1] != L':' || out->text[2] != L'\\' ||
        wcslen(requested) < 3 || requested[1] != L':' || (requested[2] != L'\\' && requested[2] != L'/'))
        return false;
    if (out->text[length - 1] == L'\\') out->text[length - 1] = L'\0';
    const wchar_t drive[] = {out->text[0], L':', L'\\', L'\0'};
    char utf8[1025];
    wchar_t relative[SPACE_RELATIVE_CAPACITY];
    if (GetDriveTypeW(drive) != DRIVE_FIXED || !space_relative_utf8(out->text + 3, utf8, sizeof(utf8)) ||
        !space_relative_path(utf8, strlen(utf8), relative) || !space_plain_path(out->text))
        return false;
    static const KNOWNFOLDERID *const locations[] = {&FOLDERID_LocalAppData, &FOLDERID_ProgramData, &FOLDERID_Windows, &FOLDERID_Profile};
    SpacePath path;
    for (size_t i = 0; i < sizeof(locations) / sizeof(locations[0]); ++i) {
        if (!space_known_folder(&path, locations[i]) || space_path_within(path.text, out->text)) return false;
        if (i < 2) {
            if (!space_path_join(&path, path.text, L"RobloxSpace") || space_path_within(out->text, path.text))
                return false;
        } else if (i == 2 && space_path_within(out->text, path.text)) return false;
    }
    const DWORD attributes = GetFileAttributesW(out->text);
    return attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

static int hex_value(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return 10 + ch - 'a';
    if (ch >= 'A' && ch <= 'F') return 10 + ch - 'A';
    return -1;
}

static bool digest_from_hex(const char *hex, BYTE bytes[32])
{
    if (strlen(hex) != 64) return false;
    for (size_t i = 0; i < 32; ++i) {
        const int a = hex_value(hex[2 * i]), b = hex_value(hex[2 * i + 1]);
        if (a < 0 || b < 0) return false;
        bytes[i] = (BYTE)(16 * a + b);
    }
    return true;
}

static int compare_entry(const void *a, const void *b)
{
    return CompareStringOrdinal(((const SpacePackageEntry *)a)->relative, -1,
        ((const SpacePackageEntry *)b)->relative, -1, TRUE) - CSTR_EQUAL;
}

static const SpacePackageEntry *find_entry(const SpacePackage *files, const wchar_t *relative)
{
    if (!files->count || wcslen(relative) >= SPACE_RELATIVE_CAPACITY) return NULL;
    SpacePackageEntry entry = {0};
    wcscpy_s(entry.relative, SPACE_RELATIVE_CAPACITY, relative);
    return bsearch(&entry, files->files, files->count, sizeof(entry), compare_entry);
}

bool space_install_record(const wchar_t *directory, SpacePackage *out)
{
    *out = (SpacePackage){0};
    SpacePath marker;
    SpaceBytes data;
    if (!space_path_join(&marker, directory, SPACE_INSTALL_RECORD) || !space_plain_path(marker.text) ||
        !space_read_state(marker.text, 5 * 1024 * 1024, &data)) return false;
    SpaceJson *root = space_json_parse(data.data, data.size);
    space_bytes_free(&data);
    if (!root) return false;
    char product[32], guid[37], path[MAX_PATH * 4];
    wchar_t wide[MAX_PATH];
    SpacePackage package = {0};
    bool ok = space_json_text(root, L"Product", product, sizeof(product)) && !strcmp(product, "RobloxSpace") &&
        space_json_text(root, L"ProductId", guid, sizeof(guid)) && !strcmp(guid, SPACE_PRODUCT_ID) &&
        space_json_text(root, L"InstallDirectory", path, sizeof(path)) &&
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, MAX_PATH) &&
        space_wide_equal(wide, directory);
    if (ok) {
        package.files = calloc(SPACE_PACKAGE_FILES, sizeof(*package.files));
        ok = package.files != NULL;
    }
    for (UINT32 i = 0; ok && i <= SPACE_PACKAGE_FILES; ++i) {
        SpaceJson *item;
        if (!space_json_array_object(root, L"Files", i, &item)) break;
        if (i == SPACE_PACKAGE_FILES || !item) { ok = false; space_json_free(item); break; }
        char relative[1025], hash[65];
        double size = 0;
        SpacePackageEntry *entry = package.files + i;
        ok = space_json_text(item, L"Path", relative, sizeof(relative)) &&
            space_json_text(item, L"SHA256", hash, sizeof(hash)) && digest_from_hex(hash, entry->digest) &&
            space_json_number(item, L"Bytes", -1, &size) && isfinite(size) && size >= 0 &&
            size <= SPACE_PACKAGE_LIMIT && floor(size) == size;
        if (ok) {
            for (char *ch = relative; *ch; ++ch) if (*ch == '\\') *ch = '/';
            ok = space_relative_path(relative, strlen(relative), entry->relative);
            entry->size = (DWORD)size;
        }
        space_json_free(item);
        if (ok) ++package.count;
    }
    space_json_free(root);
    if (ok && package.count) {
        qsort(package.files, package.count, sizeof(*package.files), compare_entry);
        for (size_t i = 1; i < package.count; ++i)
            if (!compare_entry(package.files + i - 1, package.files + i)) ok = false;
    }
    if (!ok || !package.count) {
        space_package_free(&package);
        return false;
    }
    *out = package;
    return true;
}

static bool append_text(char *buffer, size_t capacity, size_t *used, const char *data, size_t size)
{
    if (size > capacity - *used) return false;
    memcpy(buffer + *used, data, size);
    *used += size;
    return true;
}

static bool save_record(const wchar_t *stage, const wchar_t *target, const SpacePackage *package)
{
    SpaceJson *root = space_json_create();
    SpaceBytes header = {0};
    char directory[MAX_PATH * 4];
    size_t used = 0;
    const size_t capacity = 5 * 1024 * 1024;
    char *document = malloc(capacity);
    bool ok = document && root && WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, target, -1,
        directory, sizeof(directory), NULL, NULL) &&
        space_json_set_text(root, L"Product", "RobloxSpace") && space_json_set_text(root, L"ProductId", SPACE_PRODUCT_ID) &&
        space_json_set_text(root, L"InstallDirectory", directory) && space_json_serialize(root, &header) &&
        header.size > 1 && header.data[header.size - 1] == '}' &&
        append_text(document, capacity, &used, header.data, header.size - 1) &&
        append_text(document, capacity, &used, ",\"Files\":[", 10);
    for (size_t i = 0; ok && i < package->count; ++i) {
        const SpacePackageEntry *entry = package->files + i;
        SpaceJson *item = space_json_create();
        SpaceBytes text = {0};
        char name[1025], hex[65];
        space_sha256_hex(entry->digest, hex);
        ok = item && space_relative_utf8(entry->relative, name, sizeof(name)) &&
            space_json_set_text(item, L"Path", name) && space_json_set_text(item, L"SHA256", hex) &&
            space_json_set_number(item, L"Bytes", entry->size) && space_json_serialize(item, &text) &&
            (!i || append_text(document, capacity, &used, ",", 1)) &&
            append_text(document, capacity, &used, text.data, text.size);
        space_bytes_free(&text);
        space_json_free(item);
    }
    SpacePath record;
    if (ok) ok = append_text(document, capacity, &used, "]}", 2) &&
        space_path_join(&record, stage, SPACE_INSTALL_RECORD) && space_publish(record.text, document, used);
    free(document);
    space_bytes_free(&header);
    space_json_free(root);
    return ok;
}

static bool checked_match(const wchar_t *file, const SpacePackageEntry *entry, bool *match)
{
    BYTE digest[32];
    DWORD size;
    *match = false;
    if (!entry) return true;
    SetLastError(ERROR_SUCCESS);
    if (!space_sha256_file(file, digest, &size)) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
    }
    *match = size == entry->size && !memcmp(digest, entry->digest, sizeof(digest));
    return true;
}

static bool matches(const wchar_t *file, const SpacePackageEntry *entry)
{
    bool match;
    return checked_match(file, entry, &match) && match;
}

static bool note_item(void *context, const wchar_t *path, const wchar_t *relative, DWORD attributes)
{
    (void)path; (void)relative; (void)attributes;
    *(bool *)context = true;
    return true;
}

typedef struct {
    const wchar_t *stage;
    const SpacePackage *old, *next;
} Carry;

static bool keep_user_file(void *context, const wchar_t *absolute, const wchar_t *relative, DWORD attributes)
{
    const Carry *carry = context;
    if (space_wide_equal(relative, SPACE_INSTALL_RECORD)) return true;
    SpacePath to;
    if (!space_path_join(&to, carry->stage, relative)) return false;
    if (attributes & FILE_ATTRIBUTE_DIRECTORY) return space_create_directories(to.text);
    const SpacePackageEntry *known = find_entry(carry->old, relative);
    if (matches(absolute, known)) return true;
    return !find_entry(carry->next, relative) && space_plain_path(absolute) &&
        CopyFileW(absolute, to.text, TRUE);
}

static bool delete_new_file(void *context, const wchar_t *absolute, const wchar_t *relative, DWORD attributes)
{
    (void)context;
    (void)relative;
    return attributes & FILE_ATTRIBUTE_DIRECTORY || DeleteFileW(absolute);
}

static bool remove_empty_directory(void *context, const wchar_t *absolute, const wchar_t *relative, DWORD attributes)
{
    (void)relative;
    bool *removed = context;
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) && RemoveDirectoryW(absolute)) *removed = true;
    return true;
}

static void remove_empty_tree(const wchar_t *stage)
{
    bool removed;
    do {
        removed = false;
        if (!space_walk_files(stage, remove_empty_directory, &removed)) break;
    } while (removed);
    RemoveDirectoryW(stage);
}

static void remove_created_stage(const wchar_t *stage)
{
    if (space_walk_files(stage, delete_new_file, NULL))
        remove_empty_tree(stage);
}

static void retire_verified_backup(const wchar_t *backup, const SpacePackage *old)
{
    if (!old->count) {
        RemoveDirectoryW(backup);
        return;
    }
    SpacePath path;
    for (size_t i = 0; i < old->count; ++i) {
        const SpacePackageEntry *entry = &old->files[i];
        bool match;
        if (!space_path_join(&path, backup, entry->relative) || !checked_match(path.text, entry, &match) ||
            (match && !space_unlink_verified(path.text, entry->digest, entry->size)))
            return;
    }
    if (space_path_join(&path, backup, SPACE_INSTALL_RECORD) && space_plain_path(path.text))
        DeleteFileW(path.text);
    remove_empty_tree(backup);
}

bool space_install_files(const wchar_t *requested, const void *payload, size_t size,
    SpaceInstallProgress report, SpaceInstallFinish finish, void *context)
{
    SpacePath target, parent, stage, backup, file;
    SpacePackage next = {0}, old = {0};
    char id[SPACE_ID_CAPACITY];
    bool made = false, ok = false;
    if (!space_install_directory(requested, &target) || !space_package_parse(payload, size, &next) ||
        !space_path_join(&parent, target.text, L"") || !space_path_parent(&parent) ||
        !space_create_directories(parent.text) || !space_new_id(id) ||
        swprintf(stage.text, SPACE_PATH_CAPACITY, L"%ls%ls.space-stage-%.12hs", parent.text,
            parent.text[wcslen(parent.text) - 1] == L'\\' ? L"" : L"\\", id) < 0 ||
        swprintf(backup.text, SPACE_PATH_CAPACITY, L"%ls%ls.space-previous-%.12hs", parent.text,
            parent.text[wcslen(parent.text) - 1] == L'\\' ? L"" : L"\\", id) < 0)
        goto done;
    const bool exists = GetFileAttributesW(target.text) != INVALID_FILE_ATTRIBUTES;
    bool occupied = false;
    if (exists && (!space_walk_files(target.text, note_item, &occupied) ||
        (occupied && (!space_install_record(target.text, &old) ||
            !space_path_join(&file, target.text, L"RobloxSpace.exe") || !space_plain_path(file.text) ||
            GetFileAttributesW(file.text) == INVALID_FILE_ATTRIBUTES))))
        goto done;
    for (size_t i = 0; i < next.count; ++i)
        if (!space_path_join(&file, target.text, next.files[i].relative) || wcslen(file.text) >= MAX_PATH ||
            !space_path_join(&file, stage.text, next.files[i].relative) || wcslen(file.text) >= MAX_PATH)
            goto done;
    if (!(made = CreateDirectoryW(stage.text, NULL))) goto done;
    Carry carry = {stage.text, &old, &next};
    if (!space_package_extract(&next, stage.text, report, context) ||
        (exists && !space_walk_files(target.text, keep_user_file, &carry)) ||
        !save_record(stage.text, target.text, &next))
        goto done;
    if (exists && !MoveFileExW(target.text, backup.text, MOVEFILE_WRITE_THROUGH)) goto done;
    if (!MoveFileExW(stage.text, target.text, MOVEFILE_WRITE_THROUGH)) {
        if (exists) MoveFileExW(backup.text, target.text, MOVEFILE_WRITE_THROUGH);
        goto done;
    }
    made = false;
    ok = !finish || finish(context, target.text);
    if (!ok && MoveFileExW(target.text, stage.text, MOVEFILE_WRITE_THROUGH)) {
        made = true;
        if (exists) MoveFileExW(backup.text, target.text, MOVEFILE_WRITE_THROUGH);
    }
    if (ok && exists)
        retire_verified_backup(backup.text, &old);
done:
    if (made) remove_created_stage(stage.text);
    space_package_free(&old);
    space_package_free(&next);
    return ok;
}

bool space_uninstall_files(const wchar_t *requested, const wchar_t *expected_uninstaller,
    SpaceInstallFinish finish, void *context)
{
    SpacePath target, path, marker, expected;
    SpacePackage files;
    if (!space_install_directory(requested, &target) || !space_install_record(target.text, &files))
        return false;
    bool ok = false;
    const SpacePackageEntry *uninstaller = find_entry(&files, L"Uninstall.exe");
    if (!space_path_join(&expected, target.text, L"Uninstall.exe") ||
        !space_wide_equal(expected.text, expected_uninstaller) ||
        !matches(expected.text, uninstaller))
        goto done;
    for (size_t i = 0; i < files.count; ++i) {
        bool match;
        if (!space_path_join(&path, target.text, files.files[i].relative) || !space_plain_path(path.text) ||
            !checked_match(path.text, &files.files[i], &match))
            goto done;
    }
    for (size_t i = 0; i < files.count; ++i) {
        const SpacePackageEntry *entry = files.files + i;
        if (entry == uninstaller) continue;
        bool match;
        if (!space_path_join(&path, target.text, entry->relative) || !checked_match(path.text, entry, &match) ||
            (match && !space_unlink_verified(path.text, entry->digest, entry->size)))
            goto done;
    }
    if (finish && !finish(context, target.text)) goto done;
    SpaceBytes previous;
    if (!space_path_join(&marker, target.text, SPACE_INSTALL_RECORD) ||
        !space_read_state(marker.text, 5 * 1024 * 1024, &previous)) goto done;
    const bool removed_record = DeleteFileW(marker.text);
    const bool removed_self = removed_record && space_unlink_verified(expected.text, uninstaller->digest, uninstaller->size);
    if (removed_record && !removed_self) space_publish(marker.text, previous.data, previous.size);
    space_bytes_free(&previous);
    if (!removed_self) goto done;
    for (size_t i = files.count; i > 0; --i) {
        if (space_path_join(&path, target.text, files.files[i - 1].relative))
            while (space_path_parent(&path) && !space_wide_equal(path.text, target.text))
                if (space_plain_path(path.text)) RemoveDirectoryW(path.text);
    }
    RemoveDirectoryW(target.text);
    ok = true;
done:
    space_package_free(&files);
    return ok;
}
