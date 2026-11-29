#include "install_windows.h"
#include "mobile_alerts.h"

#include <roapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static void check(bool result, const char *explanation)
{
    if (!result) {
        fprintf(stderr,"%s (Windows error %lu)\n",explanation,GetLastError());
        exit(EXIT_FAILURE);
    }
}

static bool reject_finalization(void *unused, const wchar_t *target)
{
    (void)unused; (void)target;
    return false;
}

static void write_file(const wchar_t *root, const wchar_t *name, const char *data)
{
    SpacePath path;
    check(space_path_join(&path,root,name) && space_publish(path.text,data,strlen(data)),"write fixture");
}

static void read_file(const wchar_t *root, const wchar_t *name, const char *expected)
{
    SpacePath path;
    SpaceBytes bytes = {0};
    check(space_path_join(&path,root,name) && space_read_state(path.text,4096,&bytes),"read fixture");
    check(bytes.data && !strcmp(bytes.data,expected),"verify fixture contents");
    space_bytes_free(&bytes);
}

static void notification_settings(const wchar_t *root)
{
    SpacePath file;
    check(space_path_join(&file,root,L"notification-test.dat"),"notification fixture path");
    SpaceMobileSettings input = {.token="123456789:fake-secret-for-local-unit-test-only",
        .chat="123456789",.ping_url="https://hc-ping.com/ffffffff-ffff-ffff-ffff-ffffffffffff",
        .cloud_key="fixture_key_for_local_unit_test"};
    check(space_mobile_save(file.text,&input),"encrypt the notification settings");
    SpaceMobileSettings read;
    check(space_mobile_load(file.text,&read) && !strcmp(input.token,read.token) &&
        !strcmp(input.chat,read.chat) && !strcmp(input.ping_url,read.ping_url) &&
        !strcmp(input.cloud_key,read.cloud_key) && read.phone && read.cloud,"decrypt the equivalent notification settings");
    SecureZeroMemory(&read,sizeof(read));
    SpaceBytes encoded;
    check(space_read_state(file.text,65536,&encoded),"read encrypted fixture");
    check(!strstr(encoded.data,input.token) && !strstr(encoded.data,input.cloud_key),"credentials are absent from the stored plaintext");
    space_bytes_free(&encoded);
    check(DeleteFileW(file.text),"remove encrypted fixture");

    const char nonce[] = "rbx_ffffffffffffffffffffffffffffffff";
    const char payload[] = "{\"result\":[false,{\"message\":{\"text\":\"/start rbx_ffffffffffffffffffffffffffffffff\","
        "\"chat\":{\"type\":\"private\",\"id\":321}}}]}";
    char chat[20];
    check(space_telegram_chat(payload, sizeof(payload)-1,nonce,chat) && !strcmp(chat,"321"),
        "Telegram binds the matching private chat without sending a request");
}

int main(void)
{
    check(SUCCEEDED(RoInitialize(RO_INIT_MULTITHREADED)),"initialize Windows Runtime");
    SpacePath temp, root, stage, installed, launcher;
    const DWORD length = GetTempPathW(SPACE_PATH_CAPACITY,temp.text);
    char id[SPACE_ID_CAPACITY];
    check(length && length < SPACE_PATH_CAPACITY && space_new_id(id),"find fixture location");
    check(swprintf(root.text,SPACE_PATH_CAPACITY,L"%lsRobloxSpaceCTest-%hs",temp.text,id) > 0 &&
        CreateDirectoryW(root.text,NULL),"create isolated test root");
    check(space_path_join(&stage,root.text,L"payload") && CreateDirectoryW(stage.text,NULL) &&
        space_path_join(&installed,root.text,L"installed"),"create staged payload");
    wchar_t path[SPACE_RELATIVE_CAPACITY];
    check(!space_relative_path("../unsafe",9,path) && !space_relative_path("AUX.txt",7,path) &&
        !space_relative_path("a\\b",3,path),"reject unsafe Windows paths");

    write_file(stage.text,L"RobloxSpace.exe","old version");
    write_file(stage.text,L"Uninstall.exe","test uninstaller");
    write_file(stage.text,L"安装必看.html","old guide redirect");
    SpaceBytes first = {0}, next = {0};
    check(space_package_build(stage.text,NULL,&first),"create first payload");
    SpacePackage parsed;
    check(space_package_parse(first.data,first.size,&parsed) && parsed.count == 3,"verify first payload");
    space_package_free(&parsed);
    check(!space_package_parse(first.data,first.size-1,&parsed),"reject truncated installer");
    check(space_install_files(installed.text,first.data,first.size,NULL,NULL,NULL),"install in the test folder");
    read_file(installed.text,L"RobloxSpace.exe","old version");
    write_file(installed.text,L"user-data.txt","personal file");
    write_file(stage.text,L"RobloxSpace.exe","new version");
    check(space_path_join(&launcher,stage.text,L"安装必看.html") && DeleteFileW(launcher.text),"retire the old guide redirect");
    write_file(root.text,SPACE_INSTALL_GUIDE,"one bilingual guide");
    check(space_path_join(&launcher,root.text,SPACE_INSTALL_GUIDE) &&
        space_package_build(stage.text,launcher.text,&next),"create upgrade payload with the guide from the backup root");
    check(!space_install_files(installed.text,next.data,next.size,NULL,reject_finalization,NULL),"simulate finalization failure");
    read_file(installed.text,L"RobloxSpace.exe","old version");
    read_file(installed.text,L"user-data.txt","personal file");
    check(space_install_files(installed.text,next.data,next.size,NULL,NULL,NULL),"upgrade with user file");
    read_file(installed.text,SPACE_INSTALL_GUIDE,"one bilingual guide");
    check(space_path_join(&launcher,installed.text,L"安装必看.html") &&
        GetFileAttributesW(launcher.text) == INVALID_FILE_ATTRIBUTES,"discard the retired managed redirect");
    read_file(installed.text,L"RobloxSpace.exe","new version");
    read_file(installed.text,L"user-data.txt","personal file");
    check(space_path_join(&launcher,installed.text,L"RobloxSpace.exe"),"locate installed program");
    HANDLE locked = CreateFileW(launcher.text, GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    check(locked != INVALID_HANDLE_VALUE && space_path_join(&launcher,installed.text,L"Uninstall.exe") &&
        !space_uninstall_files(installed.text,launcher.text,NULL,NULL),"locked program prevents successful uninstall");
    CloseHandle(locked);
    read_file(installed.text,L"RobloxSpace.exe","new version");
    check(space_path_join(&launcher,installed.text,L"Uninstall.exe") &&
        space_uninstall_files(installed.text,launcher.text,NULL,NULL),"uninstall tracked files");
    read_file(installed.text,L"user-data.txt","personal file");
    check(GetFileAttributesW(launcher.text) == INVALID_FILE_ATTRIBUTES,"remove verified uninstaller");
    notification_settings(root.text);
    SpacePath used;
    if (space_path_join(&used,installed.text,L"user-data.txt")) DeleteFileW(used.text);
    RemoveDirectoryW(installed.text);
    if (space_path_join(&used,stage.text,L"RobloxSpace.exe")) DeleteFileW(used.text);
    if (space_path_join(&used,stage.text,L"Uninstall.exe")) DeleteFileW(used.text);
    if (space_path_join(&used,root.text,SPACE_INSTALL_GUIDE)) DeleteFileW(used.text);
    RemoveDirectoryW(stage.text);
    space_bytes_free(&first);
    space_bytes_free(&next);
    RoUninitialize();
    puts("Verified payload, transactional install, upgrade, uninstall and encrypted phone settings");
    return EXIT_SUCCESS;
}
