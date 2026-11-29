#include "viewer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { if (!(condition)) { fprintf(stderr, "Failed: %s\n", #condition); goto finish; } } while (0)

int wmain(int argc, wchar_t **argv)
{
    int result = EXIT_FAILURE;
    SpaceBytes result_ini = {0};
    SpaceViewer viewer = {0};
    HWND viewport = NULL;
    const char ini[] = "[General]\r\ncertificate=@ByteArray(test)\r\nkey=@ByteArray(test)\r\n"
        "confwarnings=true\r\n[hosts]\n1\\hostname=RobloxBeta\n1\\srvcert=@ByteArray(host)\n"
        "1\\manualaddress=127.0.0.1\n1\\manualport=62461\n";
    CHECK(argc == 2);
    CHECK(space_paired_ini(ini));
    CHECK(!space_paired_ini("[General]\ncertificate=a\nkey=a\n[hosts]\n"
        "1\\hostname=RobloxBeta\n2\\srvcert=test\n1\\manualaddress=127.0.0.1\n1\\manualport=62461\n"));
    CHECK(!space_paired_ini("[General]\ncertificate=a\nkey=a\n[hosts]\n"
        "1\\hostname=RobloxBeta\n01\\srvcert=test\n1\\manualaddress=127.0.0.1\n1\\manualport=62461\n"));
    CHECK(!space_paired_ini("[General]\ncertificate=a\nkey=a\n[hosts]\n"
        "1\\hostname=RobloxBeta\n1\\srvcert=test\n1\\manualaddress=127.0.0.1\n"
        "1\\manualport=62461\n1\\manualport=1234\n"));
    CHECK(space_viewer_clean_ini(ini, &result_ini) && result_ini.data && space_paired_ini(result_ini.data) &&
        strstr(result_ini.data, "confwarnings=false") && !strstr(result_ini.data, "confwarnings=true"));
    space_bytes_free(&result_ini);
    CHECK(space_viewer_clean_ini("[hosts]\nsize=0", &result_ini) && result_ini.data &&
        !strncmp(result_ini.data, "[General]\r\nconfwarnings=false\r\n", 31));

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    viewport = CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP,
        -30000, -30000, 640, 360, NULL, NULL, GetModuleHandleW(NULL), NULL);
    CHECK(viewport);
    wchar_t temp[SPACE_PATH_CAPACITY];
    DWORD length = GetTempPathW(SPACE_PATH_CAPACITY, temp);
    CHECK(length && length < SPACE_PATH_CAPACITY && space_viewer_start(&viewer, argv[1], temp));
    for (unsigned i = 0; i < 80 && !space_viewer_attach(&viewer, viewport); ++i)
        Sleep(25);
    CHECK(space_viewer_window(&viewer) && GetParent(space_viewer_window(&viewer)) == viewport);
    CHECK(!space_viewer_focus(&viewer, false) && !space_viewer_focus(&viewer, true));
    space_viewer_request_close(&viewer);
    CHECK(viewer.process && WaitForSingleObject(viewer.process, 3000) == WAIT_OBJECT_0 && !space_viewer_alive(&viewer));
    result = EXIT_SUCCESS;
    puts("Portable pairing, viewer embedding, focus guard and shutdown passed");
finish:
    space_bytes_free(&result_ini);
    space_viewer_terminate(&viewer);
    space_viewer_free(&viewer);
    if (viewport) DestroyWindow(viewport);
    return result;
}
