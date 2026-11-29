#ifndef SPACE_INSTALL_PAYLOAD_H
#define SPACE_INSTALL_PAYLOAD_H

#include "win_support.h"

#define SPACE_PACKAGE_LIMIT ((size_t)1024 * 1024 * 1024)
#define SPACE_PACKAGE_FILES 5000
#define SPACE_RELATIVE_CAPACITY 501
#define SPACE_INSTALL_RECORD L"RobloxSpace.install.json"
#define SPACE_INSTALL_GUIDE L"Installation-Guide.html"

typedef struct {
    wchar_t relative[SPACE_RELATIVE_CAPACITY];
    BYTE digest[32];
    const char *bytes;
    DWORD stored, size;
} SpacePackageEntry;

typedef struct {
    SpacePackageEntry *files;
    size_t count;
} SpacePackage;

typedef bool (*SpaceFileCallback)(void *context, const wchar_t *absolute, const wchar_t *relative, DWORD attributes);
typedef void (*SpaceInstallProgress)(void *context, size_t completed, size_t total);

bool space_plain_path(const wchar_t *path);
bool space_create_directories(const wchar_t *path);
bool space_relative_path(const char *name, size_t size, wchar_t out[SPACE_RELATIVE_CAPACITY]);
bool space_relative_utf8(const wchar_t *name, char *out, int capacity);
bool space_walk_files(const wchar_t *folder, SpaceFileCallback visit, void *context);
bool space_sha256(const void *data, size_t size, BYTE digest[32]);
bool space_sha256_file(const wchar_t *path, BYTE digest[32], DWORD *size);
void space_sha256_hex(const BYTE digest[32], char hex[65]);
bool space_unlink_verified(const wchar_t *path, const BYTE digest[32], DWORD size);
bool space_package_parse(const void *data, size_t size, SpacePackage *out);
bool space_package_build(const wchar_t *folder, const wchar_t *guide, SpaceBytes *out);
bool space_package_extract(const SpacePackage *package, const wchar_t *directory, SpaceInstallProgress report, void *context);
bool space_package_resource(HMODULE module, const void **data, size_t *size);
void space_package_free(SpacePackage *package);

#endif
