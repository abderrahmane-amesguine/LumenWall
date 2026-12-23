#include "WorkerW.h"

namespace {
constexpr UINT kSpawnWorkerMessage = 0x052C; // Undocumented Explorer message commonly used by live-wallpaper applications.

struct WorkerSearch {
    HWND worker = nullptr;
};

BOOL CALLBACK EnumWindowsProc(HWND topLevel, LPARAM parameter) {
    auto* search = reinterpret_cast<WorkerSearch*>(parameter);
    if (!search) return TRUE;

    HWND shellView = FindWindowExW(topLevel, nullptr, L"SHELLDLL_DefView", nullptr);
    if (shellView) {
        // The WorkerW following the desktop icon host in top-level z-order is the wallpaper surface.
        search->worker = FindWindowExW(nullptr, topLevel, L"WorkerW", nullptr);
        return FALSE;
    }
    return TRUE;
}
}

HWND FindDesktopWorkerW() {
    HWND programManager = FindWindowW(L"Progman", nullptr);
    if (!programManager) return nullptr;

    DWORD_PTR ignored = 0;
    SendMessageTimeoutW(
        programManager,
        kSpawnWorkerMessage,
        0,
        0,
        SMTO_NORMAL,
        1000,
        &ignored);

    WorkerSearch search{};
    EnumWindows(EnumWindowsProc, reinterpret_cast<LPARAM>(&search));
    return search.worker;
}
