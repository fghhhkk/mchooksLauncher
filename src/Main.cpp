#include "App.h"
#include <windows.h>
#include <shellapi.h>
#include <string>

#pragma comment(lib, "shell32.lib")

// =============================================================
//  CLEANUP WATCHDOG MODE
// =============================================================
static int RunCleanupMode(int argc, LPWSTR* argv) {
    if (argc < 4) return 1;

    DWORD pid = wcstoul(argv[2], nullptr, 10);
    std::wstring dllPath = argv[3];

    if (pid == 0 || dllPath.empty()) return 1;

    OutputDebugStringW(L"[MCHooks-Cleanup] Started\n");

    HANDLE hProc = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (hProc) {
        WaitForSingleObject(hProc, INFINITE);
        CloseHandle(hProc);
        OutputDebugStringW(L"[MCHooks-Cleanup] MC closed\n");
    }

    Sleep(500);
    SetFileAttributesW(dllPath.c_str(), FILE_ATTRIBUTE_NORMAL);

    for (int attempt = 0; attempt < 10; ++attempt) {
        if (DeleteFileW(dllPath.c_str())) {
            OutputDebugStringW(L"[MCHooks-Cleanup] Deleted OK\n");
            return 0;
        }

        if (GetFileAttributesW(dllPath.c_str()) == INVALID_FILE_ATTRIBUTES)
            return 0;

        Sleep(300);
    }

    MoveFileExW(dllPath.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    return 1;
}

// =============================================================
int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    if (argv && argc >= 2 && wcscmp(argv[1], L"--cleanup") == 0) {
        int ret = RunCleanupMode(argc, argv);
        LocalFree(argv);
        return ret;
    }

    if (argv) LocalFree(argv);

    App app;
    if (!app.Create()) return 1;

    app.Show(SW_SHOW);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}