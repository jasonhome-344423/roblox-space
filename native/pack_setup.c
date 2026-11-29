#include "install_windows.h"
#include "space_json.h"

#include <math.h>
#include <roapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static size_t verify(const wchar_t *exe)
{
    if (!space_plain_path(exe)) return 0;
    HMODULE module = LoadLibraryExW(exe,NULL,LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!module) return 0;
    const void *data;
    size_t size, count = 0;
    SpacePackage pack;
    if (space_package_resource(module,&data,&size) && space_package_parse(data,size,&pack)) {
        count = pack.count;
        space_package_free(&pack);
    }
    FreeLibrary(module);
    return count;
}

static size_t embed(const wchar_t *stub, const wchar_t *folder, const wchar_t *guide, const wchar_t *exe)
{
    SpaceBytes payload;
    if (!space_plain_path(stub) || !space_plain_path(exe) ||
        GetFileAttributesW(exe) != INVALID_FILE_ATTRIBUTES || !space_package_build(folder,guide,&payload)) return 0;
    SpacePath temporary;
    char id[SPACE_ID_CAPACITY];
    size_t count = 0;
    if (space_new_id(id) && swprintf(temporary.text,SPACE_PATH_CAPACITY,L"%ls.packing-%hs",exe,id) >= 0 &&
        CopyFileW(stub,temporary.text,TRUE)) {
        HANDLE update = BeginUpdateResourceW(temporary.text,FALSE);
        if (update) {
            const bool stored = UpdateResourceW(update,RT_RCDATA,MAKEINTRESOURCEW(301),
                MAKELANGID(LANG_NEUTRAL,SUBLANG_NEUTRAL),payload.data,(DWORD)payload.size);
            if (EndUpdateResourceW(update,!stored) && stored) {
                count = verify(temporary.text);
                if (count && !MoveFileExW(temporary.text,exe,MOVEFILE_WRITE_THROUGH)) count = 0;
            }
        }
        DeleteFileW(temporary.text);
    }
    space_bytes_free(&payload);
    return count;
}

typedef struct { wchar_t name[SPACE_RELATIVE_CAPACITY]; } ManifestPath;
typedef struct { ManifestPath *items; size_t count; } Manifest;

static bool listed(const Manifest *manifest, const wchar_t *relative)
{
    for (size_t i = 0; i < manifest->count; ++i)
        if (space_wide_equal(manifest->items[i].name,relative)) return true;
    return false;
}

static bool verify_listed(void *context, const wchar_t *path, const wchar_t *relative, DWORD attrs)
{
    (void)path;
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) || space_wide_equal(relative,L"manifest.json") ||
        listed(context,relative)) return true;
    fwprintf(stderr,L"Unlisted file: %ls\n",relative);
    return false;
}

static size_t verify_backup(const wchar_t *folder)
{
    SpacePath path;
    SpaceBytes text;
    if (!space_path_join(&path,folder,L"manifest.json") || !space_plain_path(path.text) ||
        !space_read_state(path.text,5 * 1024 * 1024,&text)) return 0;
    SpaceJson *root = space_json_parse(text.data,text.size);
    space_bytes_free(&text);
    char format[32];
    Manifest manifest = {0};
    bool ok = root && space_json_text(root,L"format",format,sizeof(format)) &&
        !strcmp(format,"roblox-space-source");
    if (ok) {
        manifest.items = calloc(SPACE_PACKAGE_FILES,sizeof(*manifest.items));
        ok = manifest.items != NULL;
    }
    for (UINT32 i = 0; ok && i <= SPACE_PACKAGE_FILES; ++i) {
        SpaceJson *entry;
        if (!space_json_array_object(root,L"files",i,&entry)) break;
        if (i == SPACE_PACKAGE_FILES || !entry) { space_json_free(entry); ok = false; break; }
        char name[1025], hash[65], computed[65];
        wchar_t *relative = manifest.items[i].name;
        BYTE digest[32];
        DWORD bytes;
        double declared = 0;
        ok = space_json_text(entry,L"path",name,sizeof(name)) && space_relative_path(name,strlen(name),relative) &&
            !space_wide_equal(relative,L"manifest.json") && !listed(&manifest,relative) &&
            space_json_text(entry,L"sha256",hash,sizeof(hash)) &&
            space_json_number(entry,L"bytes",-1,&declared) && isfinite(declared) && declared >= 0 &&
            space_path_join(&path,folder,relative) && space_sha256_file(path.text,digest,&bytes) && bytes == declared;
        if (ok) {
            space_sha256_hex(digest,computed);
            ok = !strcmp(hash,computed);
        }
        if (!ok && *relative) fwprintf(stderr,L"Backup file failed verification: %ls\n",relative);
        if (ok) ++manifest.count;
        space_json_free(entry);
    }
    if (ok && manifest.count) ok = space_walk_files(folder,verify_listed,&manifest);
    const size_t count = ok ? manifest.count : 0;
    free(manifest.items);
    space_json_free(root);
    return count;
}

static bool full_path(const wchar_t *input, SpacePath *out)
{
    const DWORD count = GetFullPathNameW(input,SPACE_PATH_CAPACITY,out->text,NULL);
    return count && count < SPACE_PATH_CAPACITY;
}

static int restore(const wchar_t *folder, int argc, wchar_t **argv)
{
    const size_t verified = verify_backup(folder);
    if (!verified) return 1;
    printf("%zu source backup files passed SHA256 verification.\n",verified);
    fflush(stdout);
    SpacePath stub, app, guide, temp, local, command = {0};
    char id[SPACE_ID_CAPACITY];
    const DWORD length = GetTempPathW(SPACE_PATH_CAPACITY,local.text);
    if (!length || length >= SPACE_PATH_CAPACITY || !space_new_id(id) ||
        swprintf(temp.text,SPACE_PATH_CAPACITY,L"%lsRobloxSpace-Setup-%hs.exe",local.text,id) < 0 ||
        !space_path_join(&stub,folder,L"tools\\RobloxSpace-Setup-Stub.exe") ||
        !space_path_join(&app,folder,L"app") || !space_path_join(&guide,app.text,SPACE_INSTALL_GUIDE) ||
        !space_quote_append(command.text,SPACE_PATH_CAPACITY,temp.text))
        return 1;
    for (int i = 0; i < argc; ++i)
        if (!space_quote_append(command.text,SPACE_PATH_CAPACITY,argv[i])) return 1;
    /* Earlier backups also stored the guide inside app. */
    const bool guide_in_app = GetFileAttributesW(guide.text) != INVALID_FILE_ATTRIBUTES;
    if ((!guide_in_app && !space_path_join(&guide,folder,SPACE_INSTALL_GUIDE)) ||
        !embed(stub.text,app.text,guide_in_app ? NULL : guide.text,temp.text)) return 1;
    STARTUPINFOW start = { .cb = sizeof(start) };
    PROCESS_INFORMATION process;
    DWORD status = ERROR_GEN_FAILURE;
    if (CreateProcessW(temp.text,command.text,NULL,NULL,FALSE,0,NULL,local.text,&start,&process)) {
        CloseHandle(process.hThread);
        if (WaitForSingleObject(process.hProcess,INFINITE) == WAIT_OBJECT_0)
            GetExitCodeProcess(process.hProcess,&status);
        CloseHandle(process.hProcess);
    }
    DeleteFileW(temp.text);
    return (int)status;
}

int wmain(int argc, wchar_t **argv)
{
    if (argc < 3 || FAILED(RoInitialize(RO_INIT_MULTITHREADED))) {
        fputs("Usage: PackSetup --embed stub.exe stage output.exe | --verify output.exe | --verify-backup folder | --restore folder [setup-options]\n",stderr);
        return ERROR_INVALID_PARAMETER;
    }
    SpacePath first, second, third;
    size_t files = 0;
    if (!full_path(argv[2],&first)) { RoUninitialize(); return ERROR_INVALID_PARAMETER; }
    if (argc == 3 && !wcscmp(argv[1],L"--verify")) files = verify(first.text);
    else if (argc == 3 && !wcscmp(argv[1],L"--verify-backup")) files = verify_backup(first.text);
    else if (argc == 5 && !wcscmp(argv[1],L"--embed") && full_path(argv[3],&second) && full_path(argv[4],&third))
        files = embed(first.text,second.text,NULL,third.text);
    else if (!wcscmp(argv[1],L"--restore")) { const int result=restore(first.text,argc-3,argv+3); RoUninitialize(); return result; }
    RoUninitialize();
    if (!files) { fputs("Could not build or verify the requested package.\n",stderr); return 1; }
    printf("%zu package files passed SHA256 verification.\n",files);
    return 0;
}
