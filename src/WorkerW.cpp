#include "WorkerW.h"

namespace {
constexpr UINT kSpawnWorkerMessage = 0x052C; // Undocumented Explorer message used by live-wallpaper applications.

BOOL CALLBACK EnumWindowsProc(HWND topLevel, LPARAM parameter) {
    if (!FindWindowExW(topLevel, nullptr, L"SHELLDLL_DefView", nullptr)) return TRUE;

    // Classic layout: the wallpaper WorkerW is a top-level window after the icon host.
    HWND candidate = FindWindowExW(nullptr, topLevel, L"WorkerW", nullptr);
    if (!candidate) return TRUE;

    *reinterpret_cast<HWND*>(parameter) = candidate;
    return FALSE;
}

HWND SearchForWallpaperWorker(HWND programManager) {
    // Windows 11 24H2+ layout: SHELLDLL_DefView and WorkerW are both children of Progman.
    // Checked first so an unrelated top-level WorkerW is not picked by mistake.
    if (FindWindowExW(programManager, nullptr, L"SHELLDLL_DefView", nullptr)) {
        if (HWND child = FindWindowExW(programManager, nullptr, L"WorkerW", nullptr)) {
            return child;
        }
    }

    HWND worker = nullptr;
    EnumWindows(EnumWindowsProc, reinterpret_cast<LPARAM>(&worker));
    return worker;
}
}

HWND FindDesktopWorkerW() {
    HWND programManager = FindWindowW(L"Progman", nullptr);
    if (!programManager) return nullptr;

    DWORD_PTR ignored = 0;
    SendMessageTimeoutW(programManager, kSpawnWorkerMessage, 0xD, 0x1,
        SMTO_NORMAL, 1000, &ignored);

    // Explorer may need a moment to create the window, so retry for about 2 seconds.
    for (int attempt = 0; attempt < 20; ++attempt) {
        programManager = FindWindowW(L"Progman", nullptr);
        if (programManager) {
            if (HWND worker = SearchForWallpaperWorker(programManager)) {
                return worker;
            }
        }
        Sleep(100);
    }

    return nullptr;
}
