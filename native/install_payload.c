#include "install_payload.h"

#include <bcrypt.h>
#include <compressapi.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static const char magic[] = "RBXPACK2";
enum { COMPRESSION_LIMIT = 32 * 1024 * 1024, NAME_LIMIT = 1024, RESOURCE_ID = 301 };

bool space_plain_path(const wchar_t *path)
{
    SpacePath current;
    if (!space_path_join(&current, path, L"")) return false;
    do {
        const DWORD attrs = GetFileAttributesW(current.text);
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            const DWORD error = GetLastError();
            if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return false;
        } else if (attrs & FILE_ATTRIBUTE_REPARSE_POINT) return false;
    } while (space_path_parent(&current));
    return true;
}

bool space_create_directories(const wchar_t *path)
{
    SpacePath full;
    DWORD count = GetFullPathNameW(path, SPACE_PATH_CAPACITY, full.text, NULL);
    if (count < 3 || count >= SPACE_PATH_CAPACITY || full.text[1] != L':' || full.text[2] != L'\\')
        return false;
    for (wchar_t *end = full.text + 3;; ++end) {
        if (*end && *end != L'\\') continue;
        const wchar_t ch = *end;
        *end = L'\0';
        DWORD attrs = GetFileAttributesW(full.text);
        if (attrs == INVALID_FILE_ATTRIBUTES &&
            (CreateDirectoryW(full.text, NULL) || GetLastError() == ERROR_ALREADY_EXISTS))
            attrs = GetFileAttributesW(full.text);
        *end = ch;
        if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
            (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
        if (!ch) return true;
    }
}

static bool reserved_name(const wchar_t *text, size_t length)
{
    const wchar_t *dot = wmemchr(text, L'.', length);
    if (dot) length = (size_t)(dot - text);
    while (length && text[length - 1] == L' ') --length;
    static const wchar_t *const reserved[] = {L"CON", L"PRN", L"AUX", L"NUL", L"CLOCK$", L"CONIN$", L"CONOUT$"};
    for (size_t i = 0; i < sizeof(reserved) / sizeof(reserved[0]); ++i)
        if (length && CompareStringOrdinal(text, (int)length, reserved[i], -1, TRUE) == CSTR_EQUAL) return true;
    return length == 4 && wcschr(L"0123456789\u00B9\u00B2\u00B3", text[3]) &&
        (CompareStringOrdinal(text, 3, L"COM", 3, TRUE) == CSTR_EQUAL ||
         CompareStringOrdinal(text, 3, L"LPT", 3, TRUE) == CSTR_EQUAL);
}

bool space_relative_path(const char *name, size_t size, wchar_t out[SPACE_RELATIVE_CAPACITY])
{
    if (!size || size > NAME_LIMIT || memchr(name, '\0', size)) return false;
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, (int)size, out, SPACE_RELATIVE_CAPACITY - 1);
    if (!length) return false;
    out[length] = L'\0';
    wchar_t *component = out;
    for (wchar_t *p = out;; ++p) {
        const wchar_t ch = *p;
        if (ch && ch != L'/') {
            if (ch < 32 || wcschr(L"\\:<>\x22|?*", ch)) return false;
            continue;
        }
        const size_t units = (size_t)(p - component);
        if (!units || units > 255 || p[-1] == L'.' || p[-1] == L' ' || reserved_name(component, units))
            return false;
        if (!ch) break;
        *p = L'\\';
        component = p + 1;
    }
    return !space_wide_equal(out, SPACE_INSTALL_RECORD);
}

bool space_relative_utf8(const wchar_t *name, char *out, int capacity)
{
    const int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name, -1, out, capacity, NULL, NULL);
    if (!length) return false;
    for (int i = 0; i < length; ++i) if (out[i] == '\\') out[i] = '/';
    return true;
}

static bool walk(const wchar_t *root, const wchar_t *relative, SpaceFileCallback visit, void *context, unsigned depth)
{
    if (depth > 64) return false;
    SpacePath *path = malloc(sizeof(*path));
    if (!path) return false;
    bool ok = space_path_join(path, root, relative) && space_path_join(path, path->text, L"*");
    WIN32_FIND_DATAW item;
    HANDLE find = ok ? FindFirstFileW(path->text, &item) : INVALID_HANDLE_VALUE;
    if (find == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        ok = ok && (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND);
        free(path);
        return ok;
    }
    do {
        if (!wcscmp(item.cFileName, L".") || !wcscmp(item.cFileName, L"..")) continue;
        wchar_t name[SPACE_RELATIVE_CAPACITY];
        const int size = swprintf(name, SPACE_RELATIVE_CAPACITY, L"%ls%ls%ls", relative, *relative ? L"\\" : L"", item.cFileName);
        if (size < 0 || (item.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            !space_path_join(path, root, name) || !visit(context, path->text, name, item.dwFileAttributes) ||
            ((item.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !walk(root, name, visit, context, depth + 1))) {
            ok = false;
            break;
        }
    } while (FindNextFileW(find, &item));
    if (ok && GetLastError() != ERROR_NO_MORE_FILES) ok = false;
    FindClose(find);
    free(path);
    return ok;
}

bool space_walk_files(const wchar_t *folder, SpaceFileCallback visit, void *context)
{
    const DWORD attrs = GetFileAttributesW(folder);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) &&
        space_plain_path(folder) && walk(folder, L"", visit, context, 0);
}

bool space_sha256(const void *data, size_t size, BYTE digest[32])
{
    static BYTE empty;
    return size <= SPACE_PACKAGE_LIMIT && BCryptHash(BCRYPT_SHA256_ALG_HANDLE, NULL, 0,
        size ? (PUCHAR)data : &empty, (ULONG)size, digest, 32) >= 0;
}

static bool digest_handle(HANDLE file, BYTE digest[32], DWORD *size)
{
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(file, &info) || (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
        info.nFileSizeHigh || info.nFileSizeLow > SPACE_PACKAGE_LIMIT) return false;
    *size = info.nFileSizeLow;
    if (!*size) return space_sha256(NULL, 0, digest);
    HANDLE map = CreateFileMappingW(file, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!map) return false;
    const void *bytes = MapViewOfFile(map, FILE_MAP_READ, 0, 0, *size);
    const bool ok = bytes && space_sha256(bytes, *size, digest);
    if (bytes) UnmapViewOfFile(bytes);
    CloseHandle(map);
    return ok;
}

bool space_sha256_file(const wchar_t *path, BYTE digest[32], DWORD *size)
{
    if (!space_plain_path(path)) return false;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) return false;
    const bool ok = digest_handle(file, digest, size);
    CloseHandle(file);
    return ok;
}

void space_sha256_hex(const BYTE digest[32], char hex[65])
{
    const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < 32; ++i) {
        hex[2 * i] = digits[digest[i] >> 4];
        hex[2 * i + 1] = digits[digest[i] & 15];
    }
    hex[64] = '\0';
}

bool space_unlink_verified(const wchar_t *path, const BYTE digest[32], DWORD size)
{
    if (!space_plain_path(path)) return false;
    HANDLE file = CreateFileW(path, GENERIC_READ | DELETE, FILE_SHARE_READ | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) return false;
    BYTE actual[32];
    DWORD length;
    FILE_DISPOSITION_INFO remove = {TRUE};
    const bool ok = digest_handle(file, actual, &length) && length == size && !memcmp(digest, actual, 32) &&
        SetFileInformationByHandle(file, FileDispositionInfo, &remove, sizeof(remove));
    CloseHandle(file);
    return ok;
}

typedef struct { const char *data; size_t size; } Input;

static const char *take(Input *input, size_t size)
{
    if (size > input->size) return NULL;
    const char *item = input->data;
    input->data += size;
    input->size -= size;
    return item;
}

static bool number(Input *input, DWORD *out)
{
    const unsigned char *data = (const unsigned char *)take(input, 4);
    if (!data) return false;
    *out = (DWORD)data[0] | (DWORD)data[1] << 8 | (DWORD)data[2] << 16 | (DWORD)data[3] << 24;
    return true;
}

static int compare_files(const void *left, const void *right)
{
    return CompareStringOrdinal(((const SpacePackageEntry *)left)->relative, -1,
        ((const SpacePackageEntry *)right)->relative, -1, TRUE) - CSTR_EQUAL;
}

static bool unique_paths(const SpacePackage *package)
{
    for (size_t i = 0; i < package->count; ++i) {
        SpacePackageEntry parent = package->files[i];
        if (i && !compare_files(&package->files[i - 1], &parent)) return false;
        wchar_t *slash;
        while ((slash = wcsrchr(parent.relative, L'\\')) != NULL) {
            *slash = L'\0';
            if (bsearch(&parent, package->files, package->count, sizeof(*package->files), compare_files)) return false;
        }
    }
    return true;
}

static bool decode_file(DECOMPRESSOR_HANDLE decoder, const SpacePackageEntry *file, SpaceBytes *output)
{
    *output = (SpaceBytes){0};
    if (file->stored == file->size) {
        output->size = file->size;
        return true;
    }
    if (!file->stored || file->stored > file->size || file->size > COMPRESSION_LIMIT)
        return false;
    output->data = malloc(file->size);
    if (!output->data) return false;
    return Decompress(decoder, file->bytes, file->stored, output->data, file->size, &output->size) &&
        output->size == file->size;
}

bool space_package_parse(const void *data, size_t size, SpacePackage *out)
{
    *out = (SpacePackage){0};
    if (size < 12 || size > SPACE_PACKAGE_LIMIT || memcmp(data, magic, sizeof(magic) - 1)) return false;
    Input input = { (const char *)data + 8, size - 8 };
    DWORD count;
    if (!number(&input, &count) || !count || count > SPACE_PACKAGE_FILES) return false;
    SpacePackage package = { calloc(count, sizeof(SpacePackageEntry)), count };
    if (!package.files) return false;
    size_t unpacked = 0;
    DECOMPRESSOR_HANDLE decoder = NULL;
    bool ok = false;
    for (size_t i = 0; i < count; ++i) {
        SpacePackageEntry *entry = package.files + i;
        DWORD name_length;
        if (!number(&input, &name_length) || !number(&input, &entry->stored) || !number(&input, &entry->size) ||
            entry->size > SPACE_PACKAGE_LIMIT - unpacked) goto finish;
        unpacked += entry->size;
        const char *digest = take(&input, 32);
        const char *name = take(&input, name_length);
        entry->bytes = take(&input, entry->stored);
        if (!name || !digest || !entry->bytes || !space_relative_path(name, name_length, entry->relative))
            goto finish;
        memcpy(entry->digest, digest, 32);
    }
    if (input.size) goto finish;
    qsort(package.files, count, sizeof(*package.files), compare_files);
    if (!unique_paths(&package) || !CreateDecompressor(COMPRESS_ALGORITHM_XPRESS_HUFF, NULL, &decoder))
        goto finish;
    for (size_t i = 0; i < count; ++i) {
        SpacePackageEntry *entry = package.files + i;
        SpaceBytes content;
        BYTE digest[32];
        const bool same = decode_file(decoder, entry, &content) &&
            space_sha256(content.data ? content.data : entry->bytes, content.size, digest) &&
            !memcmp(digest, entry->digest, sizeof(digest));
        space_bytes_free(&content);
        if (!same) goto finish;
    }
    *out = package;
    ok = true;
finish:
    if (decoder) CloseDecompressor(decoder);
    if (!ok) space_package_free(&package);
    return ok;
}

void space_package_free(SpacePackage *package)
{
    free(package->files);
    *package = (SpacePackage){0};
}

static bool write_new(const wchar_t *path, const void *data, DWORD size)
{
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written;
    const bool ok = WriteFile(file, data, size, &written, NULL) && written == size && FlushFileBuffers(file);
    CloseHandle(file);
    if (!ok) DeleteFileW(path);
    return ok;
}

bool space_package_extract(const SpacePackage *package, const wchar_t *directory, SpaceInstallProgress report, void *context)
{
    DECOMPRESSOR_HANDLE decoder;
    if (!CreateDecompressor(COMPRESS_ALGORITHM_XPRESS_HUFF, NULL, &decoder)) return false;
    SpacePath path, parent;
    bool ok = true;
    for (size_t i = 0; i < package->count; ++i) {
        const SpacePackageEntry *entry = package->files + i;
        if (!space_path_join(&path, directory, entry->relative) ||
            !space_path_join(&parent, path.text, L"") || !space_path_parent(&parent) ||
            !space_create_directories(parent.text)) { ok = false; break; }
        SpaceBytes bytes;
        ok = decode_file(decoder, entry, &bytes) && write_new(path.text, bytes.data ? bytes.data : entry->bytes, entry->size);
        space_bytes_free(&bytes);
        if (!ok) break;
        if (report) report(context, i + 1, package->count);
    }
    CloseDecompressor(decoder);
    return ok;
}

typedef struct { char *data; size_t size, capacity; DWORD files; COMPRESSOR_HANDLE compressor; } Output;

static bool append(Output *out, const void *data, size_t size)
{
    if (size > SPACE_PACKAGE_LIMIT - out->size) return false;
    const size_t total = out->size + size;
    if (total > out->capacity) {
        size_t capacity = out->capacity ? out->capacity : 64 * 1024;
        while (capacity < total) capacity *= 2;
        char *next = realloc(out->data, capacity);
        if (!next) return false;
        out->data = next;
        out->capacity = capacity;
    }
    if (size) memcpy(out->data + out->size, data, size);
    out->size = total;
    return true;
}

static bool append_number(Output *out, DWORD number)
{
    const unsigned char bytes[] = {(BYTE)number, (BYTE)(number >> 8), (BYTE)(number >> 16), (BYTE)(number >> 24)};
    return append(out, bytes, sizeof(bytes));
}

static bool build_entry(void *context, const wchar_t *absolute, const wchar_t *relative, DWORD attrs)
{
    if (attrs & FILE_ATTRIBUTE_DIRECTORY) return true;
    Output *out = context;
    if (++out->files > SPACE_PACKAGE_FILES) return false;
    char name[NAME_LIMIT + 1];
    wchar_t validated[SPACE_RELATIVE_CAPACITY];
    if (!space_relative_utf8(relative, name, sizeof(name)) ||
        !space_relative_path(name, strlen(name), validated)) return false;
    SpaceBytes bytes;
    if (!space_read_bytes(absolute, SPACE_PACKAGE_LIMIT, &bytes)) return false;
    BYTE digest[32];
    char *compressed = NULL;
    size_t stored = bytes.size;
    const wchar_t *extension = wcsrchr(relative, L'.');
    if (stored >= 2048 && stored <= COMPRESSION_LIMIT &&
        (!extension || (!space_wide_equal(extension, L".gz") && !space_wide_equal(extension, L".zip")))) {
        const size_t capacity = stored - stored / 32;
        compressed = malloc(capacity);
        SIZE_T result;
        if (compressed && Compress(out->compressor, bytes.data, stored, compressed, capacity, &result) && result && result < stored)
            stored = result;
        else { free(compressed); compressed = NULL; }
    }
    const size_t length = strlen(name);
    const bool ok = space_sha256(bytes.data, bytes.size, digest) &&
        append_number(out, (DWORD)length) && append_number(out, (DWORD)stored) && append_number(out, (DWORD)bytes.size) &&
        append(out, digest, sizeof(digest)) && append(out, name, length) &&
        append(out, compressed ? compressed : bytes.data, stored);
    space_bytes_free(&bytes);
    free(compressed);
    return ok;
}

bool space_package_build(const wchar_t *folder, const wchar_t *guide, SpaceBytes *out)
{
    *out = (SpaceBytes){0};
    Output payload = {0};
    if (!CreateCompressor(COMPRESS_ALGORITHM_XPRESS_HUFF, NULL, &payload.compressor)) return false;
    const bool ok = append(&payload, magic, sizeof(magic) - 1) && append_number(&payload, 0) &&
        space_walk_files(folder, build_entry, &payload) &&
        (!guide || (space_plain_path(guide) && build_entry(&payload, guide, SPACE_INSTALL_GUIDE, FILE_ATTRIBUTE_NORMAL))) &&
        payload.files;
    CloseCompressor(payload.compressor);
    if (ok) {
        for (unsigned i = 0; i < 4; ++i) payload.data[8 + i] = (char)(payload.files >> (8 * i));
        *out = (SpaceBytes){payload.data, payload.size};
    } else free(payload.data);
    return ok;
}

bool space_package_resource(HMODULE module, const void **data, size_t *size)
{
    HRSRC found = FindResourceW(module, MAKEINTRESOURCEW(RESOURCE_ID), RT_RCDATA);
    if (!found) return false;
    *size = SizeofResource(module, found);
    HGLOBAL loaded = LoadResource(module, found);
    *data = loaded ? LockResource(loaded) : NULL;
    return *size && *data;
}
