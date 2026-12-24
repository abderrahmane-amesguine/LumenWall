#include "ImageLoader.h"
#include "Library.h"
#include "MediaFile.h"
#include "Playlist.h"
#include "Updater.h"
#include "WallpaperHost.h"
#include "WorkerW.h"
#include "resource.h"

#include <Windows.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <mfapi.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <windowsx.h>
#include <winreg.h>

#include <algorithm>
#include <array>
#include <ctime>
#include <iterator>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace {
#ifndef LUMENWALL_VERSION_WSTR
#define LUMENWALL_VERSION_WSTR L"0.4.0"
#endif
constexpr wchar_t kAppVersion[] = LUMENWALL_VERSION_WSTR;
constexpr wchar_t kSingleInstanceMutexName[] = L"Local\\LumenWallSingleInstanceMutex";
constexpr wchar_t kControlWindowClass[] = L"LumenWallControlWindow";
constexpr wchar_t kMainWindowClass[] = L"LumenWallMainWindow";
constexpr UINT kTrayMessage = WM_APP + 10;
constexpr UINT kAppUpdateCheckedMessage = WM_APP + 20;
constexpr UINT kAppUpdateInstalledMessage = WM_APP + 21;
constexpr UINT kCommandOpen = 1000;
constexpr UINT kCommandChooseImage = 1001;
constexpr UINT kCommandOpenSettings = 1002;
constexpr UINT kCommandExit = 1003;
constexpr UINT kCommandOpenLibrary = 1004;
constexpr UINT kCommandCheckUpdates = 1005;
constexpr UINT kButtonChooseImage = 2001;
constexpr UINT kButtonOpenSettings = 2002;
constexpr UINT kButtonOpenLibrary = 2003;
constexpr UINT kButtonFill = 2004;
constexpr UINT kButtonFit = 2005;
constexpr UINT kButtonStartup = 2006;
constexpr UINT kButtonOpenLibraryFolder = 2007;
constexpr UINT kButtonPlaylistNew = 2008;
constexpr UINT kButtonPlaylistRename = 2009;
constexpr UINT kButtonPlaylistDelete = 2010;
constexpr UINT kButtonPlaylistAdd = 2011;
constexpr UINT kButtonPlaylistActive = 2012;
constexpr UINT kButtonRotationEnabled = 2013;
constexpr UINT kButtonRotationShuffle = 2014;
constexpr UINT kButtonScheduleEnabled = 2015;
constexpr UINT kButtonRotationNext = 2016;
constexpr UINT kButtonIntervalDown = 2017;
constexpr UINT kButtonIntervalUp = 2018;
constexpr UINT kButtonStartDown = 2019;
constexpr UINT kButtonStartUp = 2020;
constexpr UINT kButtonEndDown = 2021;
constexpr UINT kButtonEndUp = 2022;
constexpr UINT kButtonDayMon = 2023;
constexpr UINT kButtonDaySun = 2029;
constexpr UINT kButtonUpdateCheck = 2030;
constexpr UINT kButtonUpdateInstall = 2031;
constexpr UINT kButtonUpdateAuto = 2032;
constexpr UINT kButtonMuteAudio = 2033;
constexpr int kRenameEditId = 3001;
constexpr int kPlaylistNameEditId = 3002;
constexpr wchar_t kRenameDialogClass[] = L"LumenWallRenameDialog";
constexpr wchar_t kDeleteDialogClass[] = L"LumenWallDeleteDialog";
constexpr wchar_t kPlaylistNameDialogClass[] = L"LumenWallPlaylistNameDialog";
constexpr wchar_t kConfirmDialogClass[] = L"LumenWallConfirmDialog";
constexpr wchar_t kAddWallpapersDialogClass[] = L"LumenWallAddWallpapersDialog";
constexpr wchar_t kMessageDialogClass[] = L"LumenWallMessageDialog";
constexpr UINT kTrayIconId = 1;
constexpr UINT_PTR kWatchdogTimer = 1;
constexpr UINT_PTR kStartupUpdateTimer = 2;
constexpr UINT kWatchdogIntervalMs = 900;
constexpr int kSidebarWidth = 230;
constexpr int kContentLeft = 252;
constexpr int kContentRightPadding = 28;
constexpr int kPlaylistRowHeight = 38;
constexpr int kPlaylistRowGap = 4;
constexpr int kPlaylistItemRowHeight = 40;
constexpr int kPlaylistItemRowGap = 4;
constexpr const wchar_t* kDayLabels[7] = { L"Mo", L"Tu", L"We", L"Th", L"Fr", L"Sa", L"Su" };

constexpr COLORREF kWindowBackground = RGB(18, 20, 25);
constexpr COLORREF kSidebarBackground = RGB(22, 25, 31);
constexpr COLORREF kCardBackground = RGB(29, 33, 41);
constexpr COLORREF kCardBorder = RGB(48, 54, 65);
constexpr COLORREF kInputBackground = RGB(15, 17, 22);
constexpr COLORREF kTextPrimary = RGB(238, 241, 247);
constexpr COLORREF kTextSecondary = RGB(151, 160, 175);
constexpr COLORREF kAccent = RGB(91, 151, 255);
constexpr COLORREF kAccentPressed = RGB(64, 119, 213);
constexpr COLORREF kButtonSecondary = RGB(48, 55, 67);
constexpr COLORREF kDanger = RGB(196, 67, 78);
constexpr COLORREF kDangerPressed = RGB(166, 52, 62);
constexpr COLORREF kDangerText = RGB(255, 140, 140);
constexpr COLORREF kWarningText = RGB(238, 198, 122);

enum class View {
    Overview,
    Library,
    Playlist,
    Settings
};

enum class PlaylistHitKind {
    None,
    PlaylistRow,
    ItemRow,
    ItemUp,
    ItemDown,
    ItemRemove
};

struct PlaylistHit {
    int playlistIndex = -1;
    int itemIndex = -1;
    PlaylistHitKind kind = PlaylistHitKind::None;

    bool operator==(const PlaylistHit& other) const noexcept {
        return playlistIndex == other.playlistIndex && itemIndex == other.itemIndex && kind == other.kind;
    }
    bool operator!=(const PlaylistHit& other) const noexcept {
        return !(*this == other);
    }
};

enum class LibraryHitKind {
    None,
    Tile,
    Delete,
    Rename
};

struct LibraryHit {
    int index = -1;
    LibraryHitKind kind = LibraryHitKind::None;

    bool operator==(const LibraryHit& other) const noexcept {
        return index == other.index && kind == other.kind;
    }
    bool operator!=(const LibraryHit& other) const noexcept {
        return !(*this == other);
    }
};

enum class ButtonTone {
    Primary,
    Secondary,
    Danger
};

HINSTANCE gInstance = nullptr;
HWND gControlWindow = nullptr;
HWND gMainWindow = nullptr;
HWND gChooseButton = nullptr;
HWND gLibraryButton = nullptr;
HWND gSettingsButton = nullptr;
HWND gFillButton = nullptr;
HWND gFitButton = nullptr;
HWND gStartupButton = nullptr;
HWND gLibraryFolderButton = nullptr;
HWND gUpdateCheckButton = nullptr;
HWND gUpdateInstallButton = nullptr;
HWND gUpdateAutoButton = nullptr;
HWND gMuteButton = nullptr;
HWND gPlaylistNewButton = nullptr;
HWND gPlaylistRenameButton = nullptr;
HWND gPlaylistDeleteButton = nullptr;
HWND gPlaylistAddButton = nullptr;
HWND gPlaylistActiveButton = nullptr;
HWND gRotationEnabledButton = nullptr;
HWND gRotationShuffleButton = nullptr;
HWND gScheduleEnabledButton = nullptr;
HWND gRotationNextButton = nullptr;
HWND gIntervalDownButton = nullptr;
HWND gIntervalUpButton = nullptr;
HWND gStartDownButton = nullptr;
HWND gStartUpButton = nullptr;
HWND gEndDownButton = nullptr;
HWND gEndUpButton = nullptr;
std::array<HWND, 7> gDayButtons{};
WallpaperHost gWallpaper;
NOTIFYICONDATAW gTrayIcon{};
UINT gTaskbarCreatedMessage = 0;
std::wstring gSettingsFile;
std::wstring gCurrentWallpaper;
HBITMAP gPreviewBitmap = nullptr;
HBITMAP gBrandingLogo = nullptr;
UINT gBrandingLogoWidth = 0;
UINT gBrandingLogoHeight = 0;
HICON gAppLargeIcon = nullptr;
HICON gAppSmallIcon = nullptr;
HFONT gButtonFont = nullptr;
HFONT gTitleFont = nullptr;
HFONT gHeadingFont = nullptr;
HFONT gBodyFont = nullptr;
HFONT gSmallFont = nullptr;
HFONT gCardTitleFont = nullptr;
View gCurrentView = View::Overview;
FitMode gFitMode = FitMode::Fill;
bool gStartupEnabled = false;
bool gAutoUpdateCheck = true;
bool gUpdateChecking = false;
bool gUpdateInstalling = false;
bool gUpdateSilentCheck = false;
UpdateInfo gUpdateInfo{};
std::wstring gUpdateStatusText = L"Check GitHub Releases for newer versions.";
bool gPaused = false;
bool gMuted = false;
ULONGLONG gLastAttachAttempt = 0;
std::vector<LibraryItem> gLibrary;
int gLibraryScroll = 0;
int gLibraryMaxScroll = 0;
LibraryHit gHoveredLibraryHit{};
bool gTrackingLibraryMouse = false;
std::wstring gPlaylistsFile;
std::vector<Playlist> gPlaylists;
RotationSettings gRotation;
int gSelectedPlaylistIndex = -1;
int gPlaylistListScroll = 0;
int gPlaylistListMaxScroll = 0;
int gPlaylistItemsScroll = 0;
int gPlaylistItemsMaxScroll = 0;
PlaylistHit gHoveredPlaylistHit{};
bool gTrackingPlaylistMouse = false;
ULONGLONG gNextRotationAt = 0;
bool gScheduleWasActive = false;
std::mt19937 gRotationRng;

std::wstring GetSettingsDirectory() {
    PWSTR localAppData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &localAppData))) {
        return L"";
    }

    std::wstring directory(localAppData);
    CoTaskMemFree(localAppData);
    directory += L"\\LumenWall";
    CreateDirectoryW(directory.c_str(), nullptr);
    return directory;
}

std::wstring GetSettingsFilePath() {
    const std::wstring directory = GetSettingsDirectory();
    return directory.empty() ? L"" : directory + L"\\settings.ini";
}

std::wstring GetPlaylistsFilePath() {
    const std::wstring directory = GetSettingsDirectory();
    return directory.empty() ? L"" : directory + L"\\playlists.ini";
}

std::wstring ReadSetting(const wchar_t* section, const wchar_t* key) {
    if (gSettingsFile.empty()) return L"";
    std::array<wchar_t, 32768> buffer{};
    GetPrivateProfileStringW(section, key, L"", buffer.data(),
        static_cast<DWORD>(buffer.size()), gSettingsFile.c_str());
    return buffer.data();
}

void WriteSetting(const wchar_t* section, const wchar_t* key, const std::wstring& value) {
    if (!gSettingsFile.empty()) {
        WritePrivateProfileStringW(section, key, value.c_str(), gSettingsFile.c_str());
    }
}

FitMode ReadFitModeSetting() {
    const std::wstring value = ReadSetting(L"Display", L"FitMode");
    return _wcsicmp(value.c_str(), L"fit") == 0 ? FitMode::Fit : FitMode::Fill;
}

void SaveFitModeSetting(FitMode mode) {
    WriteSetting(L"Display", L"FitMode", mode == FitMode::Fit ? L"fit" : L"fill");
}

bool ParseBoolText(const std::wstring& value, bool fallback) {
    if (value.empty()) return fallback;
    return _wcsicmp(value.c_str(), L"0") != 0 && _wcsicmp(value.c_str(), L"false") != 0 &&
        _wcsicmp(value.c_str(), L"no") != 0 && _wcsicmp(value.c_str(), L"off") != 0;
}

bool ReadAutoUpdateSetting() {
    return ParseBoolText(ReadSetting(L"Updates", L"AutoCheck"), true);
}

void SaveAutoUpdateSetting(bool enabled) {
    WriteSetting(L"Updates", L"AutoCheck", enabled ? L"1" : L"0");
}

void LoadRotationSettings() {
    gRotation = RotationSettings{};
    gRotation.enabled = ParseBoolText(ReadSetting(L"Rotation", L"Enabled"), false);

    const std::wstring intervalText = ReadSetting(L"Rotation", L"IntervalMinutes");
    if (!intervalText.empty()) {
        gRotation.intervalMinutes = ClampRotationInterval(_wtoi(intervalText.c_str()));
    }
    gRotation.shuffle = ParseBoolText(ReadSetting(L"Rotation", L"Shuffle"), false);
    gRotation.scheduleEnabled = ParseBoolText(ReadSetting(L"Rotation", L"ScheduleEnabled"), false);

    const std::wstring startText = ReadSetting(L"Rotation", L"Start");
    if (!startText.empty()) {
        gRotation.scheduleStartMinutes = ParseTimeOfDay(startText, gRotation.scheduleStartMinutes);
    }
    const std::wstring endText = ReadSetting(L"Rotation", L"End");
    if (!endText.empty()) {
        gRotation.scheduleEndMinutes = ParseTimeOfDay(endText, gRotation.scheduleEndMinutes);
    }
    const std::wstring daysText = ReadSetting(L"Rotation", L"Days");
    if (!daysText.empty()) {
        wchar_t* end = nullptr;
        const unsigned long parsed = wcstoul(daysText.c_str(), &end, 0);
        if (end != daysText.c_str()) {
            gRotation.scheduleDaysMask = static_cast<unsigned>(parsed) & 0x7Fu;
        }
    }
    gRotation.activePlaylistId = ReadSetting(L"Rotation", L"ActivePlaylist");
}

void SaveRotationSettings() {
    WriteSetting(L"Rotation", L"Enabled", gRotation.enabled ? L"1" : L"0");
    WriteSetting(L"Rotation", L"IntervalMinutes", std::to_wstring(ClampRotationInterval(gRotation.intervalMinutes)));
    WriteSetting(L"Rotation", L"Shuffle", gRotation.shuffle ? L"1" : L"0");
    WriteSetting(L"Rotation", L"ScheduleEnabled", gRotation.scheduleEnabled ? L"1" : L"0");
    WriteSetting(L"Rotation", L"Start", FormatTimeOfDay(gRotation.scheduleStartMinutes).c_str());
    WriteSetting(L"Rotation", L"End", FormatTimeOfDay(gRotation.scheduleEndMinutes).c_str());
    WriteSetting(L"Rotation", L"Days", std::to_wstring(gRotation.scheduleDaysMask & 0x7Fu));
    WriteSetting(L"Rotation", L"ActivePlaylist", gRotation.activePlaylistId);
}

std::wstring GetExecutablePath() {
    std::array<wchar_t, 32768> path{};
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size()) return L"";
    return std::wstring(path.data(), length);
}

bool IsStartupEnabled() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
        0, KEY_READ, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD size = 0;
    const LONG result = RegQueryValueExW(key, L"LumenWall", nullptr, &type, nullptr, &size);
    RegCloseKey(key);
    return result == ERROR_SUCCESS && type == REG_SZ && size > 0;
}

bool SetStartupEnabled(bool enable) {
    const wchar_t* runKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    if (!enable) {
        const LONG result = RegDeleteKeyValueW(HKEY_CURRENT_USER, runKey, L"LumenWall");
        return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
    }

    const std::wstring executable = GetExecutablePath();
    if (executable.empty()) return false;
    const std::wstring command = L"\"" + executable + L"\"";
    const LONG result = RegSetKeyValueW(HKEY_CURRENT_USER, runKey, L"LumenWall", REG_SZ,
        command.c_str(), static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    return result == ERROR_SUCCESS;
}

std::wstring ChooseMediaFile(HWND owner) {
    std::array<wchar_t, 32768> path{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter =
        L"Supported wallpapers\0*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.tiff;*.webp;*.mp4;*.m4v;*.mov;*.wmv;*.avi\0"
        L"Images\0*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.tiff;*.webp\0"
        L"Videos\0*.mp4;*.m4v;*.mov;*.wmv;*.avi;*.mkv;*.webm\0"
        L"All files\0*.*\0\0";
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrTitle = L"Choose a wallpaper image or video";
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR;
    return GetOpenFileNameW(&dialog) ? std::wstring(path.data()) : L"";
}

void ApplyDarkWindowFrame(HWND window) {
    if (!window) return;
    const BOOL darkTitleBar = TRUE;
    DwmSetWindowAttribute(window, 20, &darkTitleBar, sizeof(darkTitleBar));
    const DWORD roundedCorners = 2;
    DwmSetWindowAttribute(window, 33, &roundedCorners, sizeof(roundedCorners));
}

void DrawRoundedPanel(HDC dc, const RECT& rect, COLORREF fill, COLORREF border, int radius = 14) {
    HBRUSH brush = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ oldBrush = SelectObject(dc, brush);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, radius, radius);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(brush);
    DeleteObject(pen);
}

void DrawTextLine(HDC dc, const wchar_t* text, RECT rect, HFONT font,
    COLORREF color, UINT format = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS) {
    HGDIOBJ oldFont = font ? SelectObject(dc, font) : nullptr;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &rect, format | DT_NOPREFIX);
    if (oldFont) SelectObject(dc, oldFont);
}

void DrawTextLine(HDC dc, const std::wstring& text, RECT rect, HFONT font,
    COLORREF color, UINT format = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS) {
    DrawTextLine(dc, text.c_str(), rect, font, color, format);
}

void DrawBitmapCover(HDC dc, HBITMAP bitmap, const RECT& destination) {
    if (!bitmap) return;
    BITMAP info{};
    if (GetObjectW(bitmap, sizeof(info), &info) != sizeof(info) || info.bmWidth <= 0 || info.bmHeight <= 0) {
        return;
    }

    const int dstWidth = destination.right - destination.left;
    const int dstHeight = destination.bottom - destination.top;
    if (dstWidth <= 0 || dstHeight <= 0) return;

    const double srcAspect = static_cast<double>(info.bmWidth) / info.bmHeight;
    const double dstAspect = static_cast<double>(dstWidth) / dstHeight;
    int srcWidth = info.bmWidth;
    int srcHeight = info.bmHeight;
    int srcX = 0;
    int srcY = 0;
    if (srcAspect > dstAspect) {
        srcWidth = static_cast<int>(info.bmHeight * dstAspect + 0.5);
        srcX = (info.bmWidth - srcWidth) / 2;
    } else {
        srcHeight = static_cast<int>(info.bmWidth / dstAspect + 0.5);
        srcY = (info.bmHeight - srcHeight) / 2;
    }

    HDC memoryDc = CreateCompatibleDC(dc);
    if (!memoryDc) return;
    HGDIOBJ oldBitmap = SelectObject(memoryDc, bitmap);
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, destination.left, destination.top, nullptr);
    StretchBlt(dc, destination.left, destination.top, dstWidth, dstHeight,
        memoryDc, srcX, srcY, srcWidth, srcHeight, SRCCOPY);
    SelectObject(memoryDc, oldBitmap);
    DeleteDC(memoryDc);
}

void DrawStyledButton(const DRAWITEMSTRUCT* item, const std::wstring& label,
    COLORREF backdropColor, ButtonTone tone) {
    if (!item || item->CtlType != ODT_BUTTON) return;

    const bool pressed = (item->itemState & ODS_SELECTED) != 0;
    const bool focused = (item->itemState & ODS_FOCUS) != 0;

    COLORREF fill = pressed ? RGB(39, 46, 57) : kButtonSecondary;
    if (tone == ButtonTone::Primary) {
        fill = pressed ? kAccentPressed : kAccent;
    } else if (tone == ButtonTone::Danger) {
        fill = pressed ? kDangerPressed : kDanger;
    }

    HBRUSH backdrop = CreateSolidBrush(backdropColor);
    FillRect(item->hDC, &item->rcItem, backdrop);
    DeleteObject(backdrop);

    HBRUSH brush = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, fill);
    HGDIOBJ oldBrush = SelectObject(item->hDC, brush);
    HGDIOBJ oldPen = SelectObject(item->hDC, pen);
    RoundRect(item->hDC, item->rcItem.left, item->rcItem.top,
        item->rcItem.right, item->rcItem.bottom, 9, 9);
    SelectObject(item->hDC, oldBrush);
    SelectObject(item->hDC, oldPen);
    DeleteObject(brush);
    DeleteObject(pen);

    SetBkMode(item->hDC, TRANSPARENT);
    SetTextColor(item->hDC, RGB(255, 255, 255));
    HGDIOBJ oldFont = gButtonFont ? SelectObject(item->hDC, gButtonFont) : nullptr;
    RECT textRect = item->rcItem;
    DrawTextW(item->hDC, label.c_str(), -1, &textRect,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (oldFont) SelectObject(item->hDC, oldFont);

    if (focused) {
        RECT focusRect = item->rcItem;
        InflateRect(&focusRect, -5, -5);
        DrawFocusRect(item->hDC, &focusRect);
    }
}

std::wstring TrimWhitespaceCopy(const std::wstring& value) {
    const size_t first = value.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) return L"";
    const size_t last = value.find_last_not_of(L" \t\r\n");
    return value.substr(first, last - first + 1);
}

HWND CreateModalDialogButton(HWND parent, const wchar_t* label, int id, const RECT& rect) {
    HWND button = CreateWindowExW(0, L"BUTTON", label,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
        rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
        parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), gInstance, nullptr);
    if (button && gButtonFont) {
        SendMessageW(button, WM_SETFONT, reinterpret_cast<WPARAM>(gButtonFont), TRUE);
    }
    return button;
}

void CloseModalDialog(HWND dialog) {
    if (HWND owner = GetWindow(dialog, GW_OWNER)) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }
    DestroyWindow(dialog);
}

HWND CreateDarkModalDialog(HWND owner, const wchar_t* className, WNDPROC proc,
    const wchar_t* title, int clientWidth, int clientHeight, void* param) {
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = proc;
    windowClass.hInstance = gInstance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = nullptr;
    windowClass.lpszClassName = className;
    windowClass.hIcon = gAppLargeIcon ? gAppLargeIcon : LoadIconW(nullptr, IDI_APPLICATION);
    windowClass.hIconSm = gAppSmallIcon ? gAppSmallIcon : windowClass.hIcon;
    if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return nullptr;
    }

    RECT bounds{ 0, 0, clientWidth, clientHeight };
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    const DWORD exStyle = WS_EX_DLGMODALFRAME;
    AdjustWindowRectEx(&bounds, style, FALSE, exStyle);
    const int width = bounds.right - bounds.left;
    const int height = bounds.bottom - bounds.top;

    RECT ownerRect{};
    GetWindowRect(owner, &ownerRect);
    int x = ownerRect.left + ((ownerRect.right - ownerRect.left) - width) / 2;
    int y = ownerRect.top + ((ownerRect.bottom - ownerRect.top) - height) / 2;

    HMONITOR monitor = MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitorInfo{};
    monitorInfo.cbSize = sizeof(monitorInfo);
    if (monitor && GetMonitorInfoW(monitor, &monitorInfo)) {
        const RECT& work = monitorInfo.rcWork;
        x = std::clamp(x, static_cast<int>(work.left), std::max(static_cast<int>(work.left), static_cast<int>(work.right) - width));
        y = std::clamp(y, static_cast<int>(work.top), std::max(static_cast<int>(work.top), static_cast<int>(work.bottom) - height));
    }

    EnableWindow(owner, FALSE);
    HWND dialog = CreateWindowExW(exStyle, className, title, style,
        x, y, width, height, owner, nullptr, gInstance, param);
    if (!dialog) {
        EnableWindow(owner, TRUE);
        return nullptr;
    }
    ApplyDarkWindowFrame(dialog);
    ShowWindow(dialog, SW_SHOW);
    SetForegroundWindow(dialog);
    return dialog;
}

void RunDarkModalLoop(HWND owner, HWND dialog, int okCommand, int cancelCommand, HWND cancelControl) {
    MSG message{};
    while (IsWindow(dialog) && GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (message.message == WM_KEYDOWN) {
            if (message.wParam == VK_ESCAPE && cancelCommand != 0) {
                PostMessageW(dialog, WM_COMMAND, static_cast<WPARAM>(cancelCommand), 0);
                continue;
            }
            if (message.wParam == VK_RETURN) {
                const int command = (cancelControl && GetFocus() == cancelControl) ? cancelCommand : okCommand;
                if (command != 0) {
                    PostMessageW(dialog, WM_COMMAND, static_cast<WPARAM>(command), 0);
                    continue;
                }
            }
        }
        if (!IsDialogMessageW(dialog, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    EnableWindow(owner, TRUE);
    SetForegroundWindow(owner);
}

struct MessageDialogState {
    std::wstring message;
    HWND okButton = nullptr;
};

LRESULT CALLBACK MessageDialogProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<MessageDialogState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        state = static_cast<MessageDialogState*>(create->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        return DefWindowProcW(window, message, wParam, lParam);
    }
    if (!state) return DefWindowProcW(window, message, wParam, lParam);

    switch (message) {
    case WM_CREATE:
        state->okButton = CreateModalDialogButton(window, L"OK", IDOK, RECT{ 366, 154, 466, 190 });
        if (state->okButton) SetFocus(state->okButton);
        return 0;

    case WM_DRAWITEM: {
        const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
        if (item && item->CtlID == IDOK) {
            DrawStyledButton(item, L"OK", kCardBackground, ButtonTone::Primary);
            return TRUE;
        }
        break;
    }

    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        HBRUSH bgBrush = CreateSolidBrush(kWindowBackground);
        FillRect(dc, &client, bgBrush);
        DeleteObject(bgBrush);

        RECT card{ 16, 16, client.right - 16, client.bottom - 16 };
        DrawRoundedPanel(dc, card, kCardBackground, kCardBorder, 14);
        DrawTextLine(dc, L"NOTICE", RECT{ 34, 30, client.right - 34, 48 },
            gCardTitleFont, kDangerText);
        DrawTextLine(dc, L"Could not complete action", RECT{ 34, 50, client.right - 34, 78 },
            gHeadingFont, kTextPrimary);
        DrawTextLine(dc, state->message, RECT{ 34, 84, client.right - 34, 144 },
            gBodyFont, kTextSecondary, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_END_ELLIPSIS);
        EndPaint(window, &paint);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL) {
            CloseModalDialog(window);
            return 0;
        }
        break;

    case WM_CLOSE:
        CloseModalDialog(window);
        return 0;

    default:
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

void ShowError(const std::wstring& message) {
    HWND owner = (gMainWindow && IsWindow(gMainWindow) && IsWindowVisible(gMainWindow)) ? gMainWindow : nullptr;
    if (!owner || !gBodyFont || !gButtonFont) {
        MessageBoxW(gMainWindow ? gMainWindow : gControlWindow, message.c_str(),
            L"LumenWall", MB_OK | MB_ICONERROR);
        return;
    }

    MessageDialogState state;
    state.message = message;
    HWND dialog = CreateDarkModalDialog(owner, kMessageDialogClass, MessageDialogProc,
        L"LumenWall", 500, 224, &state);
    if (!dialog) {
        MessageBoxW(owner, message.c_str(), L"LumenWall", MB_OK | MB_ICONERROR);
        return;
    }
    RunDarkModalLoop(owner, dialog, IDOK, IDOK, state.okButton);
}

struct RenameDialogState {
    std::wstring oldPath;
    std::wstring initialName;
    std::wstring extension;
    std::wstring result;
    std::wstring errorMessage;
    bool accepted = false;
    bool editFocused = true;
    HBRUSH inputBrush = nullptr;
    RECT inputFrame{ 34, 88, 426, 126 };
    RECT errorRect{ 34, 132, 426, 154 };
    HWND cancelButton = nullptr;
};

LRESULT CALLBACK RenameDialogProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<RenameDialogState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        state = static_cast<RenameDialogState*>(create->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        return DefWindowProcW(window, message, wParam, lParam);
    }
    if (!state) return DefWindowProcW(window, message, wParam, lParam);

    switch (message) {
    case WM_CREATE: {
        state->inputBrush = CreateSolidBrush(kInputBackground);
        HFONT font = gBodyFont ? gBodyFont : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        HWND edit = CreateWindowExW(0, L"EDIT", state->initialName.c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            state->inputFrame.left + 12, state->inputFrame.top + 9,
            (state->inputFrame.right - state->inputFrame.left) - 24, 20,
            window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kRenameEditId)), gInstance, nullptr);
        if (edit) {
            SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
            SendMessageW(edit, EM_SETSEL, 0, -1);
            SetFocus(edit);
        }
        state->cancelButton = CreateModalDialogButton(window, L"Cancel", IDCANCEL, RECT{ 222, 166, 318, 202 });
        CreateModalDialogButton(window, L"Rename", IDOK, RECT{ 330, 166, 426, 202 });
        return 0;
    }

    case WM_CTLCOLOREDIT: {
        HDC editDc = reinterpret_cast<HDC>(wParam);
        SetTextColor(editDc, kTextPrimary);
        SetBkColor(editDc, kInputBackground);
        return reinterpret_cast<LRESULT>(state->inputBrush);
    }

    case WM_DRAWITEM: {
        const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
        if (item) {
            if (item->CtlID == IDOK) {
                DrawStyledButton(item, L"Rename", kCardBackground, ButtonTone::Primary);
                return TRUE;
            }
            if (item->CtlID == IDCANCEL) {
                DrawStyledButton(item, L"Cancel", kCardBackground, ButtonTone::Secondary);
                return TRUE;
            }
        }
        break;
    }

    case WM_LBUTTONDOWN: {
        const POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        if (PtInRect(&state->inputFrame, point)) {
            if (HWND edit = GetDlgItem(window, kRenameEditId)) SetFocus(edit);
        }
        return 0;
    }

    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        HBRUSH bgBrush = CreateSolidBrush(kWindowBackground);
        FillRect(dc, &client, bgBrush);
        DeleteObject(bgBrush);

        RECT card{ 16, 16, client.right - 16, client.bottom - 16 };
        DrawRoundedPanel(dc, card, kCardBackground, kCardBorder, 14);
        DrawTextLine(dc, L"RENAME WALLPAPER", RECT{ 34, 30, client.right - 34, 48 },
            gCardTitleFont, kTextSecondary);

        const std::wstring subtitle = state->extension.empty()
            ? L"Choose a new name for this wallpaper."
            : L"Enter a new name. The " + state->extension + L" extension is kept.";
        DrawTextLine(dc, subtitle, RECT{ 34, 52, client.right - 34, 76 },
            gBodyFont, kTextSecondary);

        const COLORREF inputBorder = state->errorMessage.empty()
            ? (state->editFocused ? kAccent : kCardBorder)
            : kDanger;
        DrawRoundedPanel(dc, state->inputFrame, kInputBackground, inputBorder, 9);

        if (!state->errorMessage.empty()) {
            DrawTextLine(dc, state->errorMessage, state->errorRect, gSmallFont, kDangerText);
        }

        EndPaint(window, &paint);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_COMMAND:
        if (LOWORD(wParam) == kRenameEditId) {
            if (HIWORD(wParam) == EN_SETFOCUS || HIWORD(wParam) == EN_KILLFOCUS) {
                state->editFocused = HIWORD(wParam) == EN_SETFOCUS;
                InvalidateRect(window, &state->inputFrame, FALSE);
                return 0;
            }
            if (HIWORD(wParam) == EN_CHANGE && !state->errorMessage.empty()) {
                state->errorMessage.clear();
                InvalidateRect(window, &state->inputFrame, FALSE);
                InvalidateRect(window, &state->errorRect, FALSE);
                return 0;
            }
        }
        switch (LOWORD(wParam)) {
        case IDOK: {
            HWND edit = GetDlgItem(window, kRenameEditId);
            std::wstring text;
            if (edit) {
                const int length = std::max(0, GetWindowTextLengthW(edit));
                text.resize(static_cast<size_t>(length) + 1, L'\0');
                const int copied = GetWindowTextW(edit, text.data(), length + 1);
                text.resize(static_cast<size_t>(std::max(0, copied)));
            }

            std::wstring candidate = TrimWhitespaceCopy(text);
            if (!state->extension.empty() && candidate.size() > state->extension.size()) {
                const std::wstring tail = candidate.substr(candidate.size() - state->extension.size());
                if (_wcsicmp(tail.c_str(), state->extension.c_str()) == 0) {
                    candidate = TrimWhitespaceCopy(candidate.substr(0, candidate.size() - state->extension.size()));
                }
            }

            std::wstring error;
            if (!IsValidLibraryNameInput(candidate, error)) {
                state->errorMessage = error;
                InvalidateRect(window, &state->inputFrame, FALSE);
                InvalidateRect(window, &state->errorRect, FALSE);
                if (edit) {
                    SetFocus(edit);
                    SendMessageW(edit, EM_SETSEL, 0, -1);
                }
                return 0;
            }

            const size_t separator = state->oldPath.find_last_of(L"\\/");
            const std::wstring directory = separator == std::wstring::npos
                ? L"" : state->oldPath.substr(0, separator);
            const std::wstring destination = directory + L"\\" + candidate + state->extension;
            if (_wcsicmp(destination.c_str(), state->oldPath.c_str()) != 0 &&
                GetFileAttributesW(destination.c_str()) != INVALID_FILE_ATTRIBUTES) {
                state->errorMessage = L"A wallpaper named \"" + candidate + state->extension + L"\" already exists.";
                InvalidateRect(window, &state->inputFrame, FALSE);
                InvalidateRect(window, &state->errorRect, FALSE);
                if (edit) {
                    SetFocus(edit);
                    SendMessageW(edit, EM_SETSEL, 0, -1);
                }
                return 0;
            }

            state->result = candidate;
            state->accepted = true;
            CloseModalDialog(window);
            return 0;
        }
        case IDCANCEL:
            CloseModalDialog(window);
            return 0;
        default:
            break;
        }
        break;

    case WM_CLOSE:
        CloseModalDialog(window);
        return 0;

    case WM_DESTROY:
        if (state->inputBrush) {
            DeleteObject(state->inputBrush);
            state->inputBrush = nullptr;
        }
        return 0;

    default:
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

bool PromptForRename(HWND owner, const std::wstring& oldPath,
    const std::wstring& initialName, const std::wstring& extension, std::wstring& result) {
    if (!owner) return false;

    RenameDialogState state;
    state.oldPath = oldPath;
    state.initialName = initialName;
    state.extension = extension;

    HWND dialog = CreateDarkModalDialog(owner, kRenameDialogClass, RenameDialogProc,
        L"Rename wallpaper", 460, 238, &state);
    if (!dialog) return false;

    RunDarkModalLoop(owner, dialog, IDOK, IDCANCEL, state.cancelButton);
    if (state.accepted) {
        result = state.result;
        return true;
    }
    return false;
}

struct PlaylistNameDialogState {
    std::wstring heading;
    std::wstring subtitle;
    std::wstring confirmLabel;
    std::wstring initialName;
    std::vector<std::wstring> takenNames;
    std::wstring result;
    std::wstring errorMessage;
    bool accepted = false;
    bool editFocused = true;
    HBRUSH inputBrush = nullptr;
    RECT inputFrame{ 34, 88, 426, 126 };
    RECT errorRect{ 34, 132, 426, 154 };
    HWND cancelButton = nullptr;
};

std::wstring ReadEditText(HWND edit) {
    std::wstring text;
    if (!edit) return text;
    const int length = std::max(0, GetWindowTextLengthW(edit));
    text.resize(static_cast<size_t>(length) + 1, L'\0');
    const int copied = GetWindowTextW(edit, text.data(), length + 1);
    text.resize(static_cast<size_t>(std::max(0, copied)));
    return text;
}

LRESULT CALLBACK PlaylistNameDialogProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<PlaylistNameDialogState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        state = static_cast<PlaylistNameDialogState*>(create->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        return DefWindowProcW(window, message, wParam, lParam);
    }
    if (!state) return DefWindowProcW(window, message, wParam, lParam);

    switch (message) {
    case WM_CREATE: {
        state->inputBrush = CreateSolidBrush(kInputBackground);
        HFONT font = gBodyFont ? gBodyFont : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        HWND edit = CreateWindowExW(0, L"EDIT", state->initialName.c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            state->inputFrame.left + 12, state->inputFrame.top + 9,
            (state->inputFrame.right - state->inputFrame.left) - 24, 20,
            window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kPlaylistNameEditId)), gInstance, nullptr);
        if (edit) {
            SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
            SendMessageW(edit, EM_SETSEL, 0, -1);
            SetFocus(edit);
        }
        state->cancelButton = CreateModalDialogButton(window, L"Cancel", IDCANCEL, RECT{ 222, 166, 318, 202 });
        CreateModalDialogButton(window, state->confirmLabel.c_str(), IDOK, RECT{ 330, 166, 426, 202 });
        return 0;
    }

    case WM_CTLCOLOREDIT: {
        HDC editDc = reinterpret_cast<HDC>(wParam);
        SetTextColor(editDc, kTextPrimary);
        SetBkColor(editDc, kInputBackground);
        return reinterpret_cast<LRESULT>(state->inputBrush);
    }

    case WM_DRAWITEM: {
        const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
        if (item) {
            if (item->CtlID == IDOK) {
                DrawStyledButton(item, state->confirmLabel, kCardBackground, ButtonTone::Primary);
                return TRUE;
            }
            if (item->CtlID == IDCANCEL) {
                DrawStyledButton(item, L"Cancel", kCardBackground, ButtonTone::Secondary);
                return TRUE;
            }
        }
        break;
    }

    case WM_LBUTTONDOWN: {
        const POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        if (PtInRect(&state->inputFrame, point)) {
            if (HWND edit = GetDlgItem(window, kPlaylistNameEditId)) SetFocus(edit);
        }
        return 0;
    }

    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        HBRUSH bgBrush = CreateSolidBrush(kWindowBackground);
        FillRect(dc, &client, bgBrush);
        DeleteObject(bgBrush);

        RECT card{ 16, 16, client.right - 16, client.bottom - 16 };
        DrawRoundedPanel(dc, card, kCardBackground, kCardBorder, 14);
        DrawTextLine(dc, state->heading, RECT{ 34, 30, client.right - 34, 48 },
            gCardTitleFont, kTextSecondary);
        DrawTextLine(dc, state->subtitle, RECT{ 34, 52, client.right - 34, 76 },
            gBodyFont, kTextSecondary);

        const COLORREF inputBorder = state->errorMessage.empty()
            ? (state->editFocused ? kAccent : kCardBorder)
            : kDanger;
        DrawRoundedPanel(dc, state->inputFrame, kInputBackground, inputBorder, 9);

        if (!state->errorMessage.empty()) {
            DrawTextLine(dc, state->errorMessage, state->errorRect, gSmallFont, kDangerText);
        }
        EndPaint(window, &paint);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_COMMAND:
        if (LOWORD(wParam) == kPlaylistNameEditId) {
            if (HIWORD(wParam) == EN_SETFOCUS || HIWORD(wParam) == EN_KILLFOCUS) {
                state->editFocused = HIWORD(wParam) == EN_SETFOCUS;
                InvalidateRect(window, &state->inputFrame, FALSE);
                return 0;
            }
            if (HIWORD(wParam) == EN_CHANGE && !state->errorMessage.empty()) {
                state->errorMessage.clear();
                InvalidateRect(window, &state->inputFrame, FALSE);
                InvalidateRect(window, &state->errorRect, FALSE);
                return 0;
            }
        }
        switch (LOWORD(wParam)) {
        case IDOK: {
            HWND edit = GetDlgItem(window, kPlaylistNameEditId);
            const std::wstring candidate = TrimWhitespaceCopy(ReadEditText(edit));
            std::wstring error;
            if (!IsValidPlaylistNameInput(candidate, error)) {
                state->errorMessage = error;
            } else {
                for (const std::wstring& taken : state->takenNames) {
                    if (_wcsicmp(taken.c_str(), candidate.c_str()) == 0) {
                        state->errorMessage = L"A playlist named \"" + candidate + L"\" already exists.";
                        break;
                    }
                }
            }
            if (!state->errorMessage.empty()) {
                InvalidateRect(window, &state->inputFrame, FALSE);
                InvalidateRect(window, &state->errorRect, FALSE);
                if (edit) {
                    SetFocus(edit);
                    SendMessageW(edit, EM_SETSEL, 0, -1);
                }
                return 0;
            }
            state->result = candidate;
            state->accepted = true;
            CloseModalDialog(window);
            return 0;
        }
        case IDCANCEL:
            CloseModalDialog(window);
            return 0;
        default:
            break;
        }
        break;

    case WM_CLOSE:
        CloseModalDialog(window);
        return 0;

    case WM_DESTROY:
        if (state->inputBrush) {
            DeleteObject(state->inputBrush);
            state->inputBrush = nullptr;
        }
        return 0;

    default:
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

bool PromptForPlaylistName(HWND owner, const wchar_t* dialogTitle, const wchar_t* heading,
    const wchar_t* subtitle, const wchar_t* confirmLabel, const std::wstring& initialName,
    const std::vector<std::wstring>& takenNames, std::wstring& result) {
    if (!owner) return false;

    PlaylistNameDialogState state;
    state.heading = heading;
    state.subtitle = subtitle;
    state.confirmLabel = confirmLabel;
    state.initialName = initialName;
    state.takenNames = takenNames;

    HWND dialog = CreateDarkModalDialog(owner, kPlaylistNameDialogClass, PlaylistNameDialogProc,
        dialogTitle, 460, 238, &state);
    if (!dialog) return false;

    RunDarkModalLoop(owner, dialog, IDOK, IDCANCEL, state.cancelButton);
    if (state.accepted) {
        result = state.result;
        return true;
    }
    return false;
}

struct ConfirmDialogState {
    std::wstring heading;
    std::wstring message;
    std::wstring warning;
    std::wstring confirmLabel;
    bool confirmed = false;
    HWND cancelButton = nullptr;
};

LRESULT CALLBACK ConfirmDialogProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<ConfirmDialogState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        state = static_cast<ConfirmDialogState*>(create->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        return DefWindowProcW(window, message, wParam, lParam);
    }
    if (!state) return DefWindowProcW(window, message, wParam, lParam);

    switch (message) {
    case WM_CREATE:
        state->cancelButton = CreateModalDialogButton(window, L"Cancel", IDCANCEL, RECT{ 274, 196, 374, 232 });
        CreateModalDialogButton(window, state->confirmLabel.c_str(), IDYES, RECT{ 386, 196, 486, 232 });
        if (state->cancelButton) SetFocus(state->cancelButton);
        return 0;

    case WM_DRAWITEM: {
        const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
        if (item) {
            if (item->CtlID == IDYES) {
                DrawStyledButton(item, state->confirmLabel, kCardBackground, ButtonTone::Danger);
                return TRUE;
            }
            if (item->CtlID == IDCANCEL) {
                DrawStyledButton(item, L"Cancel", kCardBackground, ButtonTone::Secondary);
                return TRUE;
            }
        }
        break;
    }

    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        HBRUSH bgBrush = CreateSolidBrush(kWindowBackground);
        FillRect(dc, &client, bgBrush);
        DeleteObject(bgBrush);

        RECT card{ 16, 16, client.right - 16, client.bottom - 16 };
        DrawRoundedPanel(dc, card, kCardBackground, kCardBorder, 14);
        DrawTextLine(dc, state->heading, RECT{ 34, 30, client.right - 34, 50 },
            gCardTitleFont, kDangerText);
        DrawTextLine(dc, state->message, RECT{ 34, 60, client.right - 34, 136 },
            gBodyFont, kTextPrimary, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_END_ELLIPSIS);
        if (!state->warning.empty()) {
            DrawTextLine(dc, state->warning, RECT{ 34, 156, client.right - 34, 188 },
                gSmallFont, kWarningText);
        }
        EndPaint(window, &paint);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDYES:
            state->confirmed = true;
            CloseModalDialog(window);
            return 0;
        case IDCANCEL:
        case IDNO:
            CloseModalDialog(window);
            return 0;
        default:
            break;
        }
        break;

    case WM_CLOSE:
        CloseModalDialog(window);
        return 0;

    default:
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

bool ConfirmDarkDialog(HWND owner, const wchar_t* dialogTitle, const std::wstring& heading,
    const std::wstring& message, const std::wstring& warning, const std::wstring& confirmLabel) {
    if (!owner) return false;
    ConfirmDialogState state;
    state.heading = heading;
    state.message = message;
    state.warning = warning;
    state.confirmLabel = confirmLabel;

    HWND dialog = CreateDarkModalDialog(owner, kConfirmDialogClass, ConfirmDialogProc,
        dialogTitle, 520, 264, &state);
    if (!dialog) return false;

    RunDarkModalLoop(owner, dialog, IDYES, IDCANCEL, state.cancelButton);
    return state.confirmed;
}

struct DeleteDialogState {
    std::wstring name;
    HBITMAP thumbnail = nullptr;
    bool isVideo = false;
    bool isCurrent = false;
    bool confirmed = false;
    HWND cancelButton = nullptr;
};

LRESULT CALLBACK DeleteDialogProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<DeleteDialogState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        state = static_cast<DeleteDialogState*>(create->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        return DefWindowProcW(window, message, wParam, lParam);
    }
    if (!state) return DefWindowProcW(window, message, wParam, lParam);

    switch (message) {
    case WM_CREATE:
        state->cancelButton = CreateModalDialogButton(window, L"Cancel", IDCANCEL, RECT{ 274, 196, 374, 232 });
        CreateModalDialogButton(window, L"Delete", IDYES, RECT{ 386, 196, 486, 232 });
        if (state->cancelButton) SetFocus(state->cancelButton);
        return 0;

    case WM_DRAWITEM: {
        const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
        if (item) {
            if (item->CtlID == IDYES) {
                DrawStyledButton(item, L"Delete", kCardBackground, ButtonTone::Danger);
                return TRUE;
            }
            if (item->CtlID == IDCANCEL) {
                DrawStyledButton(item, L"Cancel", kCardBackground, ButtonTone::Secondary);
                return TRUE;
            }
        }
        break;
    }

    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        HBRUSH bgBrush = CreateSolidBrush(kWindowBackground);
        FillRect(dc, &client, bgBrush);
        DeleteObject(bgBrush);

        RECT card{ 16, 16, client.right - 16, client.bottom - 16 };
        DrawRoundedPanel(dc, card, kCardBackground, kCardBorder, 14);

        DrawTextLine(dc, L"DELETE WALLPAPER", RECT{ 34, 30, client.right - 34, 48 },
            gCardTitleFont, kDangerText);
        DrawTextLine(dc, L"Remove this wallpaper?",
            RECT{ 34, 50, client.right - 34, 80 }, gHeadingFont, kTextPrimary);

        RECT itemStrip{ 34, 90, client.right - 34, 164 };
        DrawRoundedPanel(dc, itemStrip, kInputBackground, kCardBorder, 10);

        RECT thumbRect{ itemStrip.left + 10, itemStrip.top + 10, itemStrip.left + 106, itemStrip.bottom - 10 };
        HBRUSH thumbBg = CreateSolidBrush(RGB(22, 25, 31));
        FillRect(dc, &thumbRect, thumbBg);
        DeleteObject(thumbBg);
        if (state->thumbnail) {
            const int saved = SaveDC(dc);
            if (saved) {
                IntersectClipRect(dc, thumbRect.left, thumbRect.top, thumbRect.right, thumbRect.bottom);
                DrawBitmapCover(dc, state->thumbnail, thumbRect);
                RestoreDC(dc, saved);
            }
        } else {
            DrawTextLine(dc, state->isVideo ? L"VIDEO" : L"IMAGE", thumbRect,
                gSmallFont, kTextSecondary, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }

        DrawTextLine(dc, state->name,
            RECT{ thumbRect.right + 14, itemStrip.top + 14, itemStrip.right - 14, itemStrip.top + 38 },
            gBodyFont, kTextPrimary);
        DrawTextLine(dc, L"Permanently deletes the file from your library.",
            RECT{ thumbRect.right + 14, itemStrip.top + 39, itemStrip.right - 14, itemStrip.top + 59 },
            gSmallFont, kTextSecondary);

        if (state->isCurrent) {
            DrawTextLine(dc, L"Currently active \u2014 deleting it will clear your desktop wallpaper.",
                RECT{ 34, 170, client.right - 34, 190 }, gSmallFont, kWarningText);
        } else {
            DrawTextLine(dc, L"This action cannot be undone.",
                RECT{ 34, 170, client.right - 34, 190 }, gSmallFont, kTextSecondary);
        }

        EndPaint(window, &paint);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDYES:
            state->confirmed = true;
            CloseModalDialog(window);
            return 0;
        case IDCANCEL:
            CloseModalDialog(window);
            return 0;
        default:
            break;
        }
        break;

    case WM_CLOSE:
        CloseModalDialog(window);
        return 0;

    default:
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

bool ConfirmDeleteWallpaper(HWND owner, const LibraryItem& item, bool isCurrent) {
    if (!owner) return false;

    DeleteDialogState state;
    state.name = item.name;
    state.thumbnail = item.thumbnail;
    state.isVideo = item.isVideo;
    state.isCurrent = isCurrent;

    HWND dialog = CreateDarkModalDialog(owner, kDeleteDialogClass, DeleteDialogProc,
        L"Delete wallpaper", 520, 264, &state);
    if (!dialog) return false;

    RunDarkModalLoop(owner, dialog, IDYES, IDCANCEL, state.cancelButton);
    return state.confirmed;
}

struct AddWallpapersLayout {
    RECT grid{};
    int columns = 4;
    int gap = 12;
    int tileWidth = 0;
    int thumbHeight = 0;
    int tileHeight = 0;
};

AddWallpapersLayout GetAddWallpapersLayout(const RECT& client) {
    AddWallpapersLayout layout;
    layout.grid = { 34, 102, client.right - 34, client.bottom - 68 };
    const int availableWidth = (layout.grid.right - layout.grid.left) - layout.gap * (layout.columns - 1);
    layout.tileWidth = availableWidth / layout.columns;
    layout.thumbHeight = ((layout.tileWidth - 16) * 9) / 16;
    layout.tileHeight = layout.thumbHeight + 42;
    return layout;
}

RECT GetAddWallpaperTileRect(const AddWallpapersLayout& layout, int scroll, size_t index) {
    const int row = static_cast<int>(index) / layout.columns;
    const int column = static_cast<int>(index) % layout.columns;
    const int x = layout.grid.left + column * (layout.tileWidth + layout.gap);
    const int y = layout.grid.top + row * (layout.tileHeight + layout.gap) - scroll;
    return RECT{ x, y, x + layout.tileWidth, y + layout.tileHeight };
}

struct AddWallpapersDialogState {
    const std::vector<LibraryItem>* library = nullptr;
    std::wstring playlistName;
    std::vector<bool> selected;
    std::vector<bool> existing;
    std::vector<size_t> addedIndices;
    std::wstring errorMessage;
    int scroll = 0;
    int maxScroll = 0;
    HWND cancelButton = nullptr;
};

void UpdateAddWallpapersScroll(AddWallpapersDialogState& state, const RECT& client) {
    const AddWallpapersLayout layout = GetAddWallpapersLayout(client);
    const size_t count = state.library ? state.library->size() : 0;
    const int rows = static_cast<int>((count + layout.columns - 1) / layout.columns);
    const int contentHeight = rows == 0 ? 0 : rows * layout.tileHeight + (rows - 1) * layout.gap;
    const int viewHeight = layout.grid.bottom - layout.grid.top;
    state.maxScroll = std::max(0, contentHeight - viewHeight);
    state.scroll = std::clamp(state.scroll, 0, state.maxScroll);
}

LRESULT CALLBACK AddWallpapersDialogProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<AddWallpapersDialogState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        state = static_cast<AddWallpapersDialogState*>(create->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        return DefWindowProcW(window, message, wParam, lParam);
    }
    if (!state) return DefWindowProcW(window, message, wParam, lParam);

    switch (message) {
    case WM_CREATE:
        state->cancelButton = CreateModalDialogButton(window, L"Cancel", IDCANCEL, RECT{ 486, 498, 602, 534 });
        CreateModalDialogButton(window, L"Add selected", IDOK, RECT{ 614, 498, 726, 534 });
        return 0;

    case WM_DRAWITEM: {
        const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
        if (item) {
            if (item->CtlID == IDOK) {
                DrawStyledButton(item, L"Add selected", kCardBackground, ButtonTone::Primary);
                return TRUE;
            }
            if (item->CtlID == IDCANCEL) {
                DrawStyledButton(item, L"Cancel", kCardBackground, ButtonTone::Secondary);
                return TRUE;
            }
        }
        break;
    }

    case WM_LBUTTONDOWN: {
        if (!state->library) return 0;
        RECT client{};
        GetClientRect(window, &client);
        UpdateAddWallpapersScroll(*state, client);
        const AddWallpapersLayout layout = GetAddWallpapersLayout(client);
        const POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        if (!PtInRect(&layout.grid, point)) return 0;
        for (size_t index = 0; index < state->library->size(); ++index) {
            const RECT tile = GetAddWallpaperTileRect(layout, state->scroll, index);
            if (!PtInRect(&tile, point)) continue;
            if (!state->existing[index]) {
                state->selected[index] = !state->selected[index];
                if (!state->errorMessage.empty()) state->errorMessage.clear();
                InvalidateRect(window, nullptr, FALSE);
            }
            break;
        }
        return 0;
    }

    case WM_MOUSEWHEEL: {
        RECT client{};
        GetClientRect(window, &client);
        const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        const int steps = delta == 0 ? 0 : (delta > 0 ? 1 : -1);
        state->scroll -= steps * 84;
        UpdateAddWallpapersScroll(*state, client);
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    }

    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        HBRUSH bgBrush = CreateSolidBrush(kWindowBackground);
        FillRect(dc, &client, bgBrush);
        DeleteObject(bgBrush);

        RECT card{ 16, 16, client.right - 16, client.bottom - 16 };
        DrawRoundedPanel(dc, card, kCardBackground, kCardBorder, 14);
        DrawTextLine(dc, L"ADD WALLPAPERS", RECT{ 34, 30, client.right - 34, 48 },
            gCardTitleFont, kTextSecondary);
        DrawTextLine(dc, L"Select wallpapers from your library to add to \"" + state->playlistName + L"\".",
            RECT{ 34, 52, client.right - 34, 74 }, gBodyFont, kTextSecondary);
        DrawTextLine(dc, L"Wallpapers already in the playlist are skipped.",
            RECT{ 34, 74, client.right - 34, 94 }, gSmallFont, kTextSecondary);

        UpdateAddWallpapersScroll(*state, client);
        const AddWallpapersLayout layout = GetAddWallpapersLayout(client);
        const size_t count = state->library ? state->library->size() : 0;
        if (count == 0) {
            DrawTextLine(dc, L"Your library is empty. Choose a wallpaper from Overview first.",
                layout.grid, gBodyFont, kTextSecondary,
                DT_CENTER | DT_VCENTER | DT_WORDBREAK);
        } else {
            const int saved = SaveDC(dc);
            if (saved) {
                IntersectClipRect(dc, layout.grid.left, layout.grid.top,
                    layout.grid.right, layout.grid.bottom);
                for (size_t index = 0; index < count; ++index) {
                    const LibraryItem& item = (*state->library)[index];
                    const RECT tile = GetAddWallpaperTileRect(layout, state->scroll, index);
                    if (tile.bottom < layout.grid.top || tile.top > layout.grid.bottom) continue;

                    const bool selected = state->selected[index] && !state->existing[index];
                    const bool existing = state->existing[index];
                    const COLORREF border = selected ? kAccent : kCardBorder;
                    DrawRoundedPanel(dc, tile, selected ? RGB(35, 45, 63) : RGB(24, 28, 35), border, 10);

                    RECT thumb{ tile.left + 8, tile.top + 8, tile.right - 8, tile.top + 8 + layout.thumbHeight };
                    HBRUSH darkBrush = CreateSolidBrush(kInputBackground);
                    FillRect(dc, &thumb, darkBrush);
                    DeleteObject(darkBrush);

                    if (item.thumbnail) {
                        const int thumbSaved = SaveDC(dc);
                        if (thumbSaved) {
                            IntersectClipRect(dc, thumb.left, thumb.top, thumb.right, thumb.bottom);
                            DrawBitmapCover(dc, item.thumbnail, thumb);
                            RestoreDC(dc, thumbSaved);
                        }
                    } else {
                        DrawTextLine(dc, item.isVideo ? L"VIDEO" : L"IMAGE", thumb,
                            gCardTitleFont, kTextSecondary, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                    }

                    if (existing) {
                        DrawRoundedPanel(dc, thumb, RGB(20, 23, 29), kCardBorder, 8);
                    }

                    RECT badge{ thumb.left + 6, thumb.top + 6, thumb.left + 72, thumb.top + 24 };
                    DrawRoundedPanel(dc, badge, kWindowBackground,
                        selected ? kAccent : kCardBorder, 7);
                    DrawTextLine(dc, existing ? L"ADDED" : (selected ? L"SELECTED" : (item.isVideo ? L"VIDEO" : L"IMAGE")),
                        badge, gSmallFont, selected ? RGB(255, 255, 255) : kTextSecondary,
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE);

                    DrawTextLine(dc, item.name,
                        RECT{ tile.left + 10, thumb.bottom + 4, tile.right - 10, tile.bottom - 4 },
                        gBodyFont, existing ? kTextSecondary : kTextPrimary);
                }
                RestoreDC(dc, saved);
            }

            const int trackHeight = layout.grid.bottom - layout.grid.top;
            if (state->maxScroll > 0 && trackHeight > 0) {
                const int thumbHeight = std::max(28, trackHeight * trackHeight / (trackHeight + state->maxScroll));
                const int thumbTop = layout.grid.top +
                    (trackHeight - thumbHeight) * std::min(state->scroll, state->maxScroll) / state->maxScroll;
                RECT track{ layout.grid.right + 8, layout.grid.top, layout.grid.right + 12, layout.grid.bottom };
                RECT thumb{ track.left, thumbTop, track.right, thumbTop + thumbHeight };
                HBRUSH trackBrush = CreateSolidBrush(RGB(31, 35, 44));
                FillRect(dc, &track, trackBrush);
                DeleteObject(trackBrush);
                HBRUSH thumbBrush = CreateSolidBrush(RGB(78, 91, 114));
                FillRect(dc, &thumb, thumbBrush);
                DeleteObject(thumbBrush);
            }
        }

        int selectedCount = 0;
        for (size_t index = 0; index < state->selected.size(); ++index) {
            if (state->selected[index] && !state->existing[index]) ++selectedCount;
        }
        const std::wstring footer = state->errorMessage.empty()
            ? (selectedCount == 0 ? std::wstring(L"Click a wallpaper to select it.")
                : std::to_wstring(selectedCount) + (selectedCount == 1 ? L" wallpaper selected" : L" wallpapers selected"))
            : state->errorMessage;
        DrawTextLine(dc, footer, RECT{ 34, 504, 474, 530 }, gSmallFont,
            state->errorMessage.empty() ? kTextSecondary : kDangerText);
        EndPaint(window, &paint);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDOK: {
            state->addedIndices.clear();
            for (size_t index = 0; index < state->selected.size(); ++index) {
                if (state->selected[index] && !state->existing[index]) {
                    state->addedIndices.push_back(index);
                }
            }
            if (state->addedIndices.empty()) {
                state->errorMessage = L"Select at least one wallpaper to add.";
                InvalidateRect(window, nullptr, FALSE);
                return 0;
            }
            CloseModalDialog(window);
            return 0;
        }
        case IDCANCEL:
            CloseModalDialog(window);
            return 0;
        default:
            break;
        }
        break;

    case WM_CLOSE:
        CloseModalDialog(window);
        return 0;

    default:
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

bool PromptAddWallpapers(HWND owner, const std::wstring& playlistName,
    const std::vector<LibraryItem>& library, const std::vector<std::wstring>& existingItems,
    std::vector<std::wstring>& addedPaths) {
    if (!owner) return false;

    AddWallpapersDialogState state;
    state.library = &library;
    state.playlistName = playlistName;
    state.selected.assign(library.size(), false);
    state.existing.assign(library.size(), false);
    for (size_t index = 0; index < library.size(); ++index) {
        for (const std::wstring& existing : existingItems) {
            if (_wcsicmp(existing.c_str(), library[index].path.c_str()) == 0) {
                state.existing[index] = true;
                break;
            }
        }
    }

    HWND dialog = CreateDarkModalDialog(owner, kAddWallpapersDialogClass, AddWallpapersDialogProc,
        L"Add wallpapers", 760, 560, &state);
    if (!dialog) return false;

    RunDarkModalLoop(owner, dialog, IDOK, IDCANCEL, state.cancelButton);
    addedPaths.clear();
    for (const size_t index : state.addedIndices) {
        if (index < library.size()) addedPaths.push_back(library[index].path);
    }
    return true;
}

std::wstring FileNameFromPath(const std::wstring& path) {
    const size_t separator = path.find_last_of(L"\\/");
    return separator == std::wstring::npos ? path : path.substr(separator + 1);
}

void UpdatePreviewBitmap(const std::wstring& path) {
    if (gPreviewBitmap) {
        DeleteObject(gPreviewBitmap);
        gPreviewBitmap = nullptr;
    }
    if (path.empty()) return;
    gPreviewBitmap = CreateShellThumbnail(path, 360, 220);
}

bool IsForegroundFullscreenApp() {
    HWND foreground = GetForegroundWindow();
    if (!foreground || !IsWindowVisible(foreground)) return false;

    DWORD processId = 0;
    GetWindowThreadProcessId(foreground, &processId);
    if (processId == GetCurrentProcessId()) return false;

    wchar_t className[256]{};
    if (GetClassNameW(foreground, className, static_cast<int>(std::size(className))) > 0) {
        if (wcscmp(className, L"Progman") == 0 ||
            wcscmp(className, L"WorkerW") == 0 ||
            wcscmp(className, L"Shell_TrayWnd") == 0 ||
            wcscmp(className, L"Shell_SecondaryTrayWnd") == 0 ||
            wcscmp(className, L"MultitaskingViewFrame") == 0 ||
            wcscmp(className, L"ForegroundStaging") == 0) {
            return false;
        }
    }

    if (IsZoomed(foreground)) return false;

    RECT windowRect{};
    if (!GetWindowRect(foreground, &windowRect)) return false;
    HMONITOR monitor = MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitorInfo{};
    monitorInfo.cbSize = sizeof(monitorInfo);
    if (!monitor || !GetMonitorInfoW(monitor, &monitorInfo)) return false;

    const RECT& bounds = monitorInfo.rcMonitor;
    constexpr int tolerance = 2;
    return windowRect.left <= bounds.left + tolerance &&
        windowRect.top <= bounds.top + tolerance &&
        windowRect.right >= bounds.right - tolerance &&
        windowRect.bottom >= bounds.bottom - tolerance;
}

bool TryAttachWallpaper(std::wstring* errorOut) {
    if (gWallpaper.IsAttached()) return true;

    HWND workerW = FindDesktopWorkerW();
    if (!workerW) {
        if (errorOut) *errorOut = L"Waiting for the Windows desktop surface (Explorer WorkerW).";
        return false;
    }

    gWallpaper.Destroy();
    std::wstring error;
    if (!gWallpaper.Create(gInstance, workerW, error)) {
        if (errorOut) *errorOut = error;
        return false;
    }

    gWallpaper.SetFitMode(gFitMode);
    gWallpaper.SetMuted(gMuted);
    gPaused = false;
    gWallpaper.SetPaused(false);

    if (!gCurrentWallpaper.empty() &&
        GetFileAttributesW(gCurrentWallpaper.c_str()) != INVALID_FILE_ATTRIBUTES) {
        std::wstring loadError;
        if (!gWallpaper.LoadWallpaper(gCurrentWallpaper, loadError) && errorOut) {
            *errorOut = loadError;
        }
    }
    return true;
}

bool ApplyMedia(const std::wstring& path, bool showError = true) {
    if (path.empty()) return false;
    if (!gWallpaper.IsAttached()) {
        std::wstring ignored;
        TryAttachWallpaper(&ignored);
    }

    const bool attached = gWallpaper.IsAttached();
    if (attached) {
        std::wstring error;
        if (!gWallpaper.LoadWallpaper(path, error)) {
            if (showError) ShowError(error);
            return false;
        }
    }

    gCurrentWallpaper = path;
    WriteSetting(L"Wallpaper", L"LastImage", path);
    UpdatePreviewBitmap(path);
    gPaused = false;
    if (gMainWindow) InvalidateRect(gMainWindow, nullptr, FALSE);
    return true;
}

void ChooseAndApplyMedia() {
    const std::wstring selected = ChooseMediaFile(gMainWindow ? gMainWindow : gControlWindow);
    if (selected.empty()) return;

    SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    std::wstring libraryPath = ImportIntoLibrary(selected);
    if (libraryPath.empty()) libraryPath = selected;
    RefreshLibrary(gLibrary);
    gHoveredLibraryHit = {};
    gLibraryScroll = 0;
    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
    ApplyMedia(libraryPath);
}

void OpenFolder(const std::wstring& directory) {
    if (!directory.empty()) {
        ShellExecuteW(gMainWindow, L"open", directory.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

void OpenSettingsFolder() {
    OpenFolder(GetSettingsDirectory());
}

void OpenLibraryFolder() {
    OpenFolder(GetLibraryDirectory());
}

HFONT MakeFont(int pointSize, int weight = FW_NORMAL) {
    return CreateFontW(-MulDiv(pointSize, 96, 72), 0, 0, 0, weight,
        FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
        L"Segoe UI");
}

void DrawAlphaBitmap(HDC dc, HBITMAP bitmap, int sourceWidth, int sourceHeight, const RECT& destination) {
    if (!bitmap || sourceWidth <= 0 || sourceHeight <= 0) return;
    const int destWidth = destination.right - destination.left;
    const int destHeight = destination.bottom - destination.top;
    if (destWidth <= 0 || destHeight <= 0) return;

    const double scale = std::min(
        static_cast<double>(destWidth) / sourceWidth,
        static_cast<double>(destHeight) / sourceHeight);
    const int drawWidth = std::max(1, static_cast<int>(sourceWidth * scale + 0.5));
    const int drawHeight = std::max(1, static_cast<int>(sourceHeight * scale + 0.5));
    const int drawX = destination.left + (destWidth - drawWidth) / 2;
    const int drawY = destination.top + (destHeight - drawHeight) / 2;

    HDC memoryDc = CreateCompatibleDC(dc);
    if (!memoryDc) return;
    HGDIOBJ oldBitmap = SelectObject(memoryDc, bitmap);
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, drawX, drawY, nullptr);
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;
    AlphaBlend(dc, drawX, drawY, drawWidth, drawHeight,
        memoryDc, 0, 0, sourceWidth, sourceHeight, blend);
    SelectObject(memoryDc, oldBitmap);
    DeleteDC(memoryDc);
}

void DrawPreview(HDC dc, const RECT& rect) {
    DrawRoundedPanel(dc, rect, RGB(15, 17, 22), kCardBorder, 10);
    const int inset = 8;
    RECT inner{ rect.left + inset, rect.top + inset, rect.right - inset, rect.bottom - inset };
    if (!gPreviewBitmap) {
        const bool video = IsVideoFilePath(gCurrentWallpaper);
        DrawTextLine(dc, gCurrentWallpaper.empty() ? L"NO PREVIEW" : (video ? L"VIDEO" : L"NO PREVIEW"),
            inner, gCardTitleFont, kTextSecondary, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        return;
    }

    const int saved = SaveDC(dc);
    if (saved) {
        IntersectClipRect(dc, inner.left, inner.top, inner.right, inner.bottom);
        DrawBitmapCover(dc, gPreviewBitmap, inner);
        RestoreDC(dc, saved);
    }
}

int ContentRight(const RECT& client) {
    return client.right - kContentRightPadding;
}

void GetOverviewMetrics(const RECT& client, RECT& hero, RECT& bottomLeft, RECT& bottomRight) {
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    const int contentRight = width - kContentRightPadding;
    const int contentBottom = height - 46;
    const int bottomCardHeight = 140;
    const int bottomTop = contentBottom - bottomCardHeight;
    const int heroTop = 108;
    const int heroBottom = bottomTop - 16;

    hero = { kContentLeft, heroTop, contentRight, heroBottom };
    const int gap = 16;
    const int cardWidth = (contentRight - kContentLeft - gap) / 2;
    bottomLeft = { kContentLeft, bottomTop, kContentLeft + cardWidth, bottomTop + bottomCardHeight };
    bottomRight = { kContentLeft + cardWidth + gap, bottomTop, contentRight, bottomTop + bottomCardHeight };
}

struct LibraryLayout {
    int left = 0;
    int right = 0;
    int top = 0;
    int bottom = 0;
    int gap = 16;
    int columns = 3;
    int tileWidth = 0;
    int thumbHeight = 0;
    int tileHeight = 0;
};

LibraryLayout GetLibraryLayout(const RECT& client) {
    LibraryLayout layout;
    layout.left = kContentLeft;
    layout.right = client.right - kContentRightPadding;
    layout.top = 104;
    layout.bottom = client.bottom - 48;
    const int availableWidth = layout.right - layout.left - layout.gap * (layout.columns - 1);
    layout.tileWidth = availableWidth / layout.columns;
    layout.thumbHeight = (layout.tileWidth * 9) / 16;
    layout.tileHeight = layout.thumbHeight + 44;
    return layout;
}

void UpdateLibraryScrollLimit(const RECT& client) {
    const LibraryLayout layout = GetLibraryLayout(client);
    const int rows = static_cast<int>((gLibrary.size() + layout.columns - 1) / layout.columns);
    const int contentHeight = rows == 0 ? 0 : rows * layout.tileHeight + (rows - 1) * layout.gap;
    const int viewHeight = layout.bottom - layout.top;
    gLibraryMaxScroll = std::max(0, contentHeight - viewHeight);
    gLibraryScroll = std::min(std::max(0, gLibraryScroll), gLibraryMaxScroll);
}

RECT GetLibraryTileRect(const LibraryLayout& layout, size_t index) {
    const int row = static_cast<int>(index) / layout.columns;
    const int column = static_cast<int>(index) % layout.columns;
    const int x = layout.left + column * (layout.tileWidth + layout.gap);
    const int y = layout.top + row * (layout.tileHeight + layout.gap) - gLibraryScroll;
    return RECT{ x, y, x + layout.tileWidth, y + layout.tileHeight };
}

RECT GetLibraryThumbRect(const LibraryLayout& layout, const RECT& tile) {
    return RECT{ tile.left + 8, tile.top + 8, tile.right - 8, tile.top + 8 + layout.thumbHeight };
}

RECT GetLibraryDeleteRect(const LibraryLayout& layout, const RECT& tile) {
    const RECT thumb = GetLibraryThumbRect(layout, tile);
    return RECT{ thumb.right - 32, thumb.top + 8, thumb.right - 8, thumb.top + 32 };
}

RECT GetLibraryRenameRect(const LibraryLayout& layout, const RECT& tile) {
    const RECT thumb = GetLibraryThumbRect(layout, tile);
    return RECT{ tile.right - 70, thumb.bottom + 8, tile.right - 12, thumb.bottom + 30 };
}

LibraryHit HitLibraryItem(const RECT& client, POINT point) {
    const LibraryLayout layout = GetLibraryLayout(client);
    if (point.x < layout.left || point.x >= layout.right ||
        point.y < layout.top || point.y >= layout.bottom) {
        return {};
    }
    for (size_t index = 0; index < gLibrary.size(); ++index) {
        const RECT tile = GetLibraryTileRect(layout, index);
        if (!PtInRect(&tile, point)) continue;
        const RECT deleteRect = GetLibraryDeleteRect(layout, tile);
        if (PtInRect(&deleteRect, point)) {
            return { static_cast<int>(index), LibraryHitKind::Delete };
        }
        const RECT renameRect = GetLibraryRenameRect(layout, tile);
        if (PtInRect(&renameRect, point)) {
            return { static_cast<int>(index), LibraryHitKind::Rename };
        }
        return { static_cast<int>(index), LibraryHitKind::Tile };
    }
    return {};
}

int FindActivePlaylistIndex() {
    if (gRotation.activePlaylistId.empty()) return -1;
    for (size_t index = 0; index < gPlaylists.size(); ++index) {
        if (_wcsicmp(gPlaylists[index].id.c_str(), gRotation.activePlaylistId.c_str()) == 0) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

bool IsSelectedPlaylistActive() {
    if (gSelectedPlaylistIndex < 0 || gSelectedPlaylistIndex >= static_cast<int>(gPlaylists.size())) {
        return false;
    }
    return _wcsicmp(gPlaylists[static_cast<size_t>(gSelectedPlaylistIndex)].id.c_str(),
        gRotation.activePlaylistId.c_str()) == 0;
}

void SavePlaylistsFile() {
    SavePlaylists(gPlaylistsFile, gPlaylists);
}

void UpdatePlaylistPathsAfterRename(const std::wstring& oldPath, const std::wstring& newPath) {
    bool changed = false;
    for (Playlist& playlist : gPlaylists) {
        for (std::wstring& item : playlist.items) {
            if (_wcsicmp(item.c_str(), oldPath.c_str()) == 0) {
                item = newPath;
                changed = true;
            }
        }
    }
    if (changed) SavePlaylistsFile();
}

void RemovePathFromPlaylists(const std::wstring& path) {
    bool changed = false;
    for (Playlist& playlist : gPlaylists) {
        const size_t before = playlist.items.size();
        playlist.items.erase(std::remove_if(playlist.items.begin(), playlist.items.end(),
            [&](const std::wstring& item) { return _wcsicmp(item.c_str(), path.c_str()) == 0; }),
            playlist.items.end());
        if (playlist.items.size() != before) changed = true;
    }
    if (changed) SavePlaylistsFile();
}

ULONGLONG RotationIntervalMs() {
    return static_cast<ULONGLONG>(ClampRotationInterval(gRotation.intervalMinutes)) * 60ULL * 1000ULL;
}

bool IsAvailablePlaylistItem(const std::wstring& path) {
    if (path.empty() || !IsSupportedMediaPath(path)) return false;
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool RotateToNextWallpaper(bool quiet) {
    const int playlistIndex = FindActivePlaylistIndex();
    if (playlistIndex < 0) {
        if (!quiet) ShowError(L"Choose a playlist for rotation first using \"Use for rotation\".");
        return false;
    }

    const Playlist& playlist = gPlaylists[static_cast<size_t>(playlistIndex)];
    const size_t count = playlist.items.size();
    if (count == 0) {
        if (!quiet) ShowError(L"The rotation playlist is empty. Add wallpapers to it first.");
        return false;
    }

    size_t start = count;
    for (size_t index = 0; index < count; ++index) {
        if (!gCurrentWallpaper.empty() &&
            _wcsicmp(playlist.items[index].c_str(), gCurrentWallpaper.c_str()) == 0) {
            start = index;
            break;
        }
    }

    std::vector<std::wstring> candidates;
    auto consider = [&](size_t index) {
        const std::wstring& candidate = playlist.items[index];
        if (!IsAvailablePlaylistItem(candidate)) return;
        if (!gCurrentWallpaper.empty() &&
            _wcsicmp(candidate.c_str(), gCurrentWallpaper.c_str()) == 0) {
            return;
        }
        candidates.push_back(candidate);
    };
    if (start == count) {
        for (size_t index = 0; index < count; ++index) consider(index);
    } else {
        for (size_t step = 1; step < count; ++step) consider((start + step) % count);
    }

    if (candidates.size() > 1 && gRotation.shuffle) {
        std::shuffle(candidates.begin(), candidates.end(), gRotationRng);
    }

    if (candidates.empty()) {
        if (!quiet) {
            ShowError(L"No other available wallpapers in the rotation playlist. Add wallpapers or check missing files.");
        }
        return false;
    }

    for (const std::wstring& candidate : candidates) {
        if (ApplyMedia(candidate, !quiet)) return true;
    }
    if (!quiet) ShowError(L"None of the wallpapers in the rotation playlist could be loaded.");
    return false;
}

void ResetRotationRuntime() {
    gNextRotationAt = 0;
    if (!gRotation.enabled) {
        gScheduleWasActive = false;
        return;
    }
    SYSTEMTIME now{};
    GetLocalTime(&now);
    const bool inWindow = !gRotation.scheduleEnabled ||
        IsWithinSchedule(gRotation, MinuteOfDayFromSystemTime(now), now.wDayOfWeek);
    gScheduleWasActive = inWindow;
    if (inWindow) {
        gNextRotationAt = GetTickCount64() + RotationIntervalMs();
    }
}

void TickRotation() {
    if (!gRotation.enabled) {
        gNextRotationAt = 0;
        return;
    }

    SYSTEMTIME now{};
    GetLocalTime(&now);
    const bool inWindow = !gRotation.scheduleEnabled ||
        IsWithinSchedule(gRotation, MinuteOfDayFromSystemTime(now), now.wDayOfWeek);
    bool stateChanged = false;

    if (gRotation.scheduleEnabled) {
        if (inWindow && !gScheduleWasActive) {
            gScheduleWasActive = true;
            RotateToNextWallpaper(true);
            gNextRotationAt = GetTickCount64() + RotationIntervalMs();
            if (gMainWindow) InvalidateRect(gMainWindow, nullptr, FALSE);
            return;
        }
        if (!inWindow && gScheduleWasActive) {
            gScheduleWasActive = false;
            gNextRotationAt = 0;
            if (gMainWindow) InvalidateRect(gMainWindow, nullptr, FALSE);
            return;
        }
        if (!inWindow) return;
    } else if (!gScheduleWasActive) {
        gScheduleWasActive = true;
        stateChanged = true;
    }

    const ULONGLONG nowTick = GetTickCount64();
    if (gNextRotationAt == 0) {
        gNextRotationAt = nowTick + RotationIntervalMs();
        if (stateChanged && gMainWindow) InvalidateRect(gMainWindow, nullptr, FALSE);
        return;
    }
    if (nowTick >= gNextRotationAt) {
        RotateToNextWallpaper(true);
        gNextRotationAt = nowTick + RotationIntervalMs();
        if (gMainWindow) InvalidateRect(gMainWindow, nullptr, FALSE);
    } else if (stateChanged && gMainWindow) {
        InvalidateRect(gMainWindow, nullptr, FALSE);
    }
}

void DeleteLibraryWallpaper(size_t index) {
    if (!gMainWindow || index >= gLibrary.size()) return;
    const LibraryItem item = gLibrary[index];
    const std::wstring path = item.path;
    const bool deletingCurrent = !gCurrentWallpaper.empty() &&
        _wcsicmp(gCurrentWallpaper.c_str(), path.c_str()) == 0;

    if (!ConfirmDeleteWallpaper(gMainWindow, item, deletingCurrent)) {
        return;
    }

    if (deletingCurrent) {
        gWallpaper.ClearWallpaper();
        gPaused = false;
    }

    std::wstring error;
    if (!DeleteLibraryItem(path, error)) {
        if (deletingCurrent) {
            std::wstring ignored;
            gWallpaper.LoadWallpaper(path, ignored);
        }
        ShowError(error);
        return;
    }

    if (deletingCurrent) {
        gCurrentWallpaper.clear();
        WriteSetting(L"Wallpaper", L"LastImage", L"");
        UpdatePreviewBitmap(L"");
    }
    RemovePathFromPlaylists(path);

    RefreshLibrary(gLibrary);
    gHoveredLibraryHit = {};
    RECT client{};
    GetClientRect(gMainWindow, &client);
    UpdateLibraryScrollLimit(client);
    InvalidateRect(gMainWindow, nullptr, FALSE);
}

void RenameLibraryWallpaper(size_t index) {
    if (!gMainWindow || index >= gLibrary.size()) return;
    const std::wstring oldPath = gLibrary[index].path;
    const std::wstring oldName = gLibrary[index].name;
    const size_t dot = oldName.find_last_of(L'.');
    const std::wstring initialName = (dot == std::wstring::npos || dot == 0)
        ? oldName : oldName.substr(0, dot);
    const std::wstring extension = (dot == std::wstring::npos || dot == 0)
        ? L"" : oldName.substr(dot);

    std::wstring newName;
    if (!PromptForRename(gMainWindow, oldPath, initialName, extension, newName)) return;

    const bool renamingCurrent = !gCurrentWallpaper.empty() &&
        _wcsicmp(gCurrentWallpaper.c_str(), oldPath.c_str()) == 0;
    if (renamingCurrent) {
        gWallpaper.ClearWallpaper();
        gPaused = false;
    }

    std::wstring newPath;
    std::wstring error;
    if (!RenameLibraryItem(oldPath, newName, newPath, error)) {
        if (renamingCurrent) {
            std::wstring ignored;
            gWallpaper.LoadWallpaper(oldPath, ignored);
        }
        ShowError(error);
        return;
    }

    if (renamingCurrent) {
        gCurrentWallpaper = newPath;
        WriteSetting(L"Wallpaper", L"LastImage", newPath);
        UpdatePreviewBitmap(newPath);
        std::wstring loadError;
        if (!gWallpaper.LoadWallpaper(newPath, loadError)) {
            ShowError(loadError);
        }
    }
    UpdatePlaylistPathsAfterRename(oldPath, newPath);

    RefreshLibrary(gLibrary);
    gHoveredLibraryHit = {};
    RECT client{};
    GetClientRect(gMainWindow, &client);
    UpdateLibraryScrollLimit(client);
    InvalidateRect(gMainWindow, nullptr, FALSE);
}

RECT GetSidebarNavRect(int index) {
    const int top = 122 + index * 52;
    return RECT{ 14, top, kSidebarWidth - 16, top + 44 };
}

int HitSidebarNav(POINT point) {
    for (int index = 0; index < 4; ++index) {
        RECT rect = GetSidebarNavRect(index);
        if (PtInRect(&rect, point)) return index;
    }
    return -1;
}

void DrawSidebar(HDC dc, const RECT& client) {
    const int height = client.bottom - client.top;
    RECT sidebar{ 0, 0, kSidebarWidth, height };
    HBRUSH sidebarBrush = CreateSolidBrush(kSidebarBackground);
    FillRect(dc, &sidebar, sidebarBrush);
    DeleteObject(sidebarBrush);

    RECT logoRect{ 22, 22, kSidebarWidth - 20, 78 };
    if (gBrandingLogo) {
        DrawAlphaBitmap(dc, gBrandingLogo, static_cast<int>(gBrandingLogoWidth),
            static_cast<int>(gBrandingLogoHeight), logoRect);
    } else {
        DrawTextLine(dc, L"LumenWall", RECT{ 26, 24, kSidebarWidth - 16, 56 }, gTitleFont, kTextPrimary);
    }
    DrawTextLine(dc, L"LIGHTWEIGHT WALLPAPER", RECT{ 26, 82, kSidebarWidth - 16, 102 }, gSmallFont, kTextSecondary);

    const wchar_t* labels[] = { L"Overview", L"Library", L"Playlist", L"Settings" };
    for (int index = 0; index < 4; ++index) {
        RECT rect = GetSidebarNavRect(index);
        const bool active = static_cast<int>(gCurrentView) == index;
        if (active) {
            DrawRoundedPanel(dc, rect, RGB(36, 43, 55), RGB(36, 43, 55), 9);
            RECT marker{ rect.left, rect.top + 9, rect.left + 3, rect.bottom - 9 };
            HBRUSH markerBrush = CreateSolidBrush(kAccent);
            FillRect(dc, &marker, markerBrush);
            DeleteObject(markerBrush);
        }
        RECT textRect{ rect.left + 18, rect.top, rect.right - 10, rect.bottom };
        DrawTextLine(dc, labels[index], textRect, gButtonFont,
            active ? RGB(235, 242, 255) : kTextSecondary);
    }

    DrawTextLine(dc, L"IMAGES & VIDEO", RECT{ 26, height - 122, kSidebarWidth - 14, height - 102 },
        gSmallFont, kTextSecondary);
    DrawTextLine(dc, L"Direct3D 11", RECT{ 26, height - 96, kSidebarWidth - 14, height - 74 },
        gBodyFont, kTextPrimary);
    DrawTextLine(dc, L"Media Foundation", RECT{ 26, height - 74, kSidebarWidth - 14, height - 52 },
        gBodyFont, kTextSecondary);
    DrawTextLine(dc, std::wstring(L"v") + kAppVersion + L"  /  Phase 3",
        RECT{ 26, height - 40, kSidebarWidth - 14, height - 20 },
        gSmallFont, RGB(111, 120, 135));
}

void DrawOverview(HDC dc, const RECT& client) {
    RECT hero{};
    RECT renderCard{};
    RECT playbackCard{};
    GetOverviewMetrics(client, hero, renderCard, playbackCard);
    DrawRoundedPanel(dc, hero, kCardBackground, kCardBorder, 16);

    const int left = hero.left + 28;
    DrawTextLine(dc, L"CURRENT WALLPAPER", RECT{ left, hero.top + 22, left + 280, hero.top + 48 },
        gCardTitleFont, kTextSecondary);
    DrawTextLine(dc, L"Desktop surface", RECT{ left, hero.top + 52, left + 260, hero.top + 78 },
        gBodyFont, kTextSecondary);

    const std::wstring name = gCurrentWallpaper.empty()
        ? std::wstring(L"No wallpaper selected")
        : FileNameFromPath(gCurrentWallpaper);
    DrawTextLine(dc, name, RECT{ left, hero.top + 82, hero.right - 360, hero.top + 126 },
        gHeadingFont, kTextPrimary);
    const std::wstring path = gCurrentWallpaper.empty()
        ? std::wstring(L"Choose an image or video to get started.")
        : gCurrentWallpaper;
    DrawTextLine(dc, path, RECT{ left, hero.top + 126, hero.right - 360, hero.top + 154 },
        gBodyFont, kTextSecondary);

    std::wstring pillText;
    COLORREF pillFill = RGB(62, 55, 42);
    COLORREF pillBorder = RGB(90, 76, 52);
    COLORREF pillTextColor = RGB(238, 198, 122);
    if (gCurrentWallpaper.empty()) {
        pillText = L"WAITING FOR WALLPAPER";
    } else if (gPaused) {
        pillText = L"PAUSED - FULLSCREEN APP ACTIVE";
        pillFill = RGB(62, 55, 42);
        pillBorder = RGB(90, 76, 52);
        pillTextColor = RGB(238, 198, 122);
    } else if (IsVideoFilePath(gCurrentWallpaper)) {
        pillText = L"VIDEO WALLPAPER ACTIVE";
        pillFill = RGB(31, 65, 51);
        pillBorder = RGB(42, 91, 68);
        pillTextColor = RGB(145, 230, 177);
    } else {
        pillText = L"DESKTOP WALLPAPER ACTIVE";
        pillFill = RGB(31, 65, 51);
        pillBorder = RGB(42, 91, 68);
        pillTextColor = RGB(145, 230, 177);
    }

    RECT activePill{ left, hero.top + 168, left + 300, hero.top + 192 };
    DrawRoundedPanel(dc, activePill, pillFill, pillBorder, 12);
    DrawTextLine(dc, pillText, activePill, gSmallFont, pillTextColor,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    RECT previewRect{ hero.right - 328, hero.top + 28, hero.right - 28, hero.top + 198 };
    DrawPreview(dc, previewRect);

    DrawRoundedPanel(dc, renderCard, kCardBackground, kCardBorder, 14);
    DrawRoundedPanel(dc, playbackCard, kCardBackground, kCardBorder, 14);

    DrawTextLine(dc, L"RENDERER", RECT{ renderCard.left + 22, renderCard.top + 16, renderCard.right - 16, renderCard.top + 40 },
        gCardTitleFont, kTextSecondary);
    DrawTextLine(dc, L"Direct3D 11", RECT{ renderCard.left + 22, renderCard.top + 44, renderCard.right - 16, renderCard.top + 74 },
        gHeadingFont, kTextPrimary);
    DrawTextLine(dc, L"Images via WIC, videos via Media Foundation.", 
        RECT{ renderCard.left + 22, renderCard.top + 82, renderCard.right - 16, renderCard.top + 108 },
        gBodyFont, kTextSecondary);

    DrawTextLine(dc, L"PLAYBACK", RECT{ playbackCard.left + 22, playbackCard.top + 16, playbackCard.right - 16, playbackCard.top + 40 },
        gCardTitleFont, kTextSecondary);
    DrawTextLine(dc, L"Auto-pause", RECT{ playbackCard.left + 22, playbackCard.top + 44, playbackCard.right - 16, playbackCard.top + 74 },
        gHeadingFont, kTextPrimary);
    DrawTextLine(dc, L"Pauses video while a fullscreen app or game is open.",
        RECT{ playbackCard.left + 22, playbackCard.top + 82, playbackCard.right - 16, playbackCard.top + 108 },
        gBodyFont, kTextSecondary);

    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    DrawTextLine(dc, std::wstring(L"LUMENWALL ") + kAppVersion + L"  /  IMAGES & VIDEO",
        RECT{ kContentLeft, height - 32, width - kContentRightPadding, height - 12 },
        gSmallFont, RGB(111, 120, 135));
}

void DrawLibrary(HDC dc, const RECT& client) {
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    const LibraryLayout layout = GetLibraryLayout(client);

    DrawTextLine(dc, L"Your library", RECT{ kContentLeft, 22, width - 220, 58 },
        gHeadingFont, kTextPrimary);
    DrawTextLine(dc, L"Saved wallpapers. Click one to apply it, Rename to change its name, or \u00D7 to delete.",
        RECT{ kContentLeft, 60, width - kContentRightPadding, 86 }, gBodyFont, kTextSecondary);

    const int saved = SaveDC(dc);
    if (saved) {
        IntersectClipRect(dc, layout.left, layout.top, layout.right, layout.bottom);
        if (gLibrary.empty()) {
            RECT emptyRect{ layout.left, layout.top, layout.right, layout.top + 180 };
            DrawTextLine(dc, L"Your library is empty", emptyRect, gHeadingFont, kTextSecondary,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            RECT hintRect{ layout.left, layout.top + 58, layout.right, layout.top + 88 };
            DrawTextLine(dc, L"Choose a wallpaper from Overview and it will be saved here automatically.",
                hintRect, gBodyFont, kTextSecondary, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }

        for (size_t index = 0; index < gLibrary.size(); ++index) {
            const LibraryItem& item = gLibrary[index];
            const RECT tile = GetLibraryTileRect(layout, index);
            if (tile.bottom < layout.top || tile.top > layout.bottom) continue;

            const bool current = !gCurrentWallpaper.empty() && _wcsicmp(gCurrentWallpaper.c_str(), item.path.c_str()) == 0;
            const bool hoveredItem = gHoveredLibraryHit.index == static_cast<int>(index);
            const bool hoveredDelete = hoveredItem && gHoveredLibraryHit.kind == LibraryHitKind::Delete;
            const bool hoveredRename = hoveredItem && gHoveredLibraryHit.kind == LibraryHitKind::Rename;
            const COLORREF tileBorder = current ? kAccent : (hoveredItem ? RGB(74, 84, 102) : kCardBorder);
            DrawRoundedPanel(dc, tile, kCardBackground, tileBorder, 12);

            const RECT thumb = GetLibraryThumbRect(layout, tile);
            RECT thumbBack{ thumb.left, thumb.top, thumb.right, thumb.bottom };
            HBRUSH darkBrush = CreateSolidBrush(kInputBackground);
            FillRect(dc, &thumbBack, darkBrush);
            DeleteObject(darkBrush);

            if (item.thumbnail) {
                const int thumbSaved = SaveDC(dc);
                if (thumbSaved) {
                    IntersectClipRect(dc, thumb.left, thumb.top, thumb.right, thumb.bottom);
                    DrawBitmapCover(dc, item.thumbnail, thumb);
                    RestoreDC(dc, thumbSaved);
                }
            } else {
                DrawTextLine(dc, item.isVideo ? L"VIDEO" : L"IMAGE", thumb, gCardTitleFont, kTextSecondary,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }

            if (item.isVideo) {
                RECT badge{ thumb.left + 8, thumb.top + 8, thumb.left + 58, thumb.top + 26 };
                DrawRoundedPanel(dc, badge, kWindowBackground, kCardBorder, 7);
                DrawTextLine(dc, L"VIDEO", badge, gSmallFont, kTextPrimary,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }

            const RECT deleteRect = GetLibraryDeleteRect(layout, tile);
            DrawRoundedPanel(dc, deleteRect,
                hoveredDelete ? kDanger : kWindowBackground,
                hoveredDelete ? RGB(224, 96, 107) : RGB(96, 56, 62), 8);
            DrawTextLine(dc, L"\u00D7", deleteRect, gButtonFont,
                hoveredDelete ? RGB(255, 255, 255) : kDangerText,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE);

            const RECT renameRect = GetLibraryRenameRect(layout, tile);
            DrawRoundedPanel(dc, renameRect,
                hoveredRename ? kButtonSecondary : RGB(39, 46, 57),
                hoveredRename ? kAccent : kCardBorder, 7);
            DrawTextLine(dc, L"Rename", renameRect, gSmallFont,
                hoveredRename ? RGB(255, 255, 255) : kTextPrimary,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE);

            RECT nameRect{ tile.left + 12, thumb.bottom + 4, renameRect.left - 8, tile.bottom - 4 };
            DrawTextLine(dc, item.name, nameRect, gBodyFont, current ? kTextPrimary : kTextSecondary);
        }
        RestoreDC(dc, saved);
    }

    const int trackHeight = layout.bottom - layout.top;
    if (gLibraryMaxScroll > 0 && trackHeight > 0 && trackHeight + gLibraryMaxScroll > 0) {
        const int rawThumbHeight = trackHeight * trackHeight / (trackHeight + gLibraryMaxScroll);
        const int thumbHeight = std::max(28, rawThumbHeight);
        const int thumbTop = layout.top +
            (trackHeight - thumbHeight) * std::min(gLibraryScroll, gLibraryMaxScroll) / gLibraryMaxScroll;
        RECT track{ layout.right + 10, layout.top, layout.right + 15, layout.bottom };
        RECT thumb{ track.left, thumbTop, track.right, thumbTop + thumbHeight };
        HBRUSH trackBrush = CreateSolidBrush(RGB(31, 35, 44));
        FillRect(dc, &track, trackBrush);
        DeleteObject(trackBrush);
        HBRUSH thumbBrush = CreateSolidBrush(RGB(78, 91, 114));
        FillRect(dc, &thumb, thumbBrush);
        DeleteObject(thumbBrush);
    }

    DrawTextLine(dc, std::wstring(L"LUMENWALL ") + kAppVersion + L"  /  LIBRARY",
        RECT{ kContentLeft, height - 32, width - kContentRightPadding, height - 12 },
        gSmallFont, RGB(111, 120, 135));
}

struct SettingsLayout {
    RECT fitCard{};
    RECT startupCard{};
    RECT playbackCard{};
    RECT updateCard{};
    RECT fillButton{};
    RECT fitButton{};
    RECT startupButton{};
    RECT updateCheckButton{};
    RECT updateInstallButton{};
    RECT updateAutoButton{};
    RECT muteButton{};
    RECT settingsFolderButton{};
    RECT libraryFolderButton{};
};

SettingsLayout GetSettingsLayout(const RECT& client) {
    SettingsLayout layout;
    const int left = kContentLeft;
    const int right = ContentRight(client);
    const int gap = 14;
    const int totalWidth = std::max(400, right - left);
    const int colWidth = (totalWidth - gap) / 2;
    const int rightColLeft = left + colWidth + gap;

    layout.fitCard = RECT{ left, 104, left + colWidth, 284 };
    layout.startupCard = RECT{ rightColLeft, 104, right, 284 };
    layout.playbackCard = RECT{ left, 300, left + colWidth, 518 };
    layout.updateCard = RECT{ rightColLeft, 300, right, 518 };

    const int fitBtnWidth = std::max(115, (colWidth - 48 - 10) / 2);
    layout.fillButton = RECT{ layout.fitCard.left + 24, 214, layout.fitCard.left + 24 + fitBtnWidth, 252 };
    layout.fitButton = RECT{ layout.fillButton.right + 10, 214, layout.fillButton.right + 10 + fitBtnWidth, 252 };

    const int startupWidth = std::min(270, colWidth - 48);
    layout.startupButton = RECT{ layout.startupCard.left + 24, 214, layout.startupCard.left + 24 + startupWidth, 252 };

    const int updateActionWidth = std::max(120, (colWidth - 48 - 10) / 2);
    layout.updateCheckButton = RECT{
        layout.updateCard.left + 24, 418,
        layout.updateCard.left + 24 + updateActionWidth, 454
    };
    layout.updateInstallButton = RECT{
        layout.updateCheckButton.right + 10, 418,
        layout.updateCheckButton.right + 10 + updateActionWidth, 454
    };
    layout.updateAutoButton = RECT{
        layout.updateCard.left + 24, 464,
        layout.updateCard.left + 24 + std::min(260, colWidth - 48), 498
    };

    layout.muteButton = RECT{
        layout.playbackCard.left + 24, layout.playbackCard.top + 180,
        layout.playbackCard.left + 24 + std::min(220, colWidth - 48), layout.playbackCard.top + 212
    };
    layout.settingsFolderButton = RECT{ left, 536, left + 190, 576 };
    layout.libraryFolderButton = RECT{ left + 202, 536, left + 392, 576 };
    return layout;
}

void DrawSettings(HDC dc, const RECT& client) {
    const int height = client.bottom - client.top;
    const int right = ContentRight(client);
    const SettingsLayout layout = GetSettingsLayout(client);

    DrawTextLine(dc, L"Settings", RECT{ kContentLeft, 22, right, 58 }, gHeadingFont, kTextPrimary);
    DrawTextLine(dc, L"Tune how wallpapers fill the screen, startup behavior, and updates.",
        RECT{ kContentLeft, 60, right, 86 }, gBodyFont, kTextSecondary);

    DrawRoundedPanel(dc, layout.fitCard, kCardBackground, kCardBorder, 14);
    DrawRoundedPanel(dc, layout.startupCard, kCardBackground, kCardBorder, 14);
    DrawRoundedPanel(dc, layout.playbackCard, kCardBackground, kCardBorder, 14);
    DrawRoundedPanel(dc, layout.updateCard, kCardBackground, kCardBorder, 14);

    DrawTextLine(dc, L"WALLPAPER FIT",
        RECT{ layout.fitCard.left + 24, layout.fitCard.top + 16, layout.fitCard.right - 24, layout.fitCard.top + 40 },
        gCardTitleFont, kTextSecondary);
    DrawTextLine(dc, L"Fill crops to cover every pixel; Fit shows the whole wallpaper with black bars.",
        RECT{ layout.fitCard.left + 24, layout.fitCard.top + 46, layout.fitCard.right - 24, layout.fitCard.top + 96 },
        gBodyFont, kTextSecondary, DT_LEFT | DT_TOP | DT_WORDBREAK);

    DrawTextLine(dc, L"STARTUP",
        RECT{ layout.startupCard.left + 24, layout.startupCard.top + 16, layout.startupCard.right - 24, layout.startupCard.top + 40 },
        gCardTitleFont, kTextSecondary);
    DrawTextLine(dc, L"Launch with Windows",
        RECT{ layout.startupCard.left + 24, layout.startupCard.top + 42, layout.startupCard.right - 24, layout.startupCard.top + 72 },
        gHeadingFont, kTextPrimary);
    DrawTextLine(dc, L"Start LumenWall automatically when you sign in.",
        RECT{ layout.startupCard.left + 24, layout.startupCard.top + 76, layout.startupCard.right - 24, layout.startupCard.top + 104 },
        gBodyFont, kTextSecondary, DT_LEFT | DT_TOP | DT_WORDBREAK);

    DrawTextLine(dc, L"AUTO-PAUSE",
        RECT{ layout.playbackCard.left + 24, layout.playbackCard.top + 16, layout.playbackCard.right - 24, layout.playbackCard.top + 40 },
        gCardTitleFont, kTextSecondary);
    DrawTextLine(dc, L"Fullscreen aware",
        RECT{ layout.playbackCard.left + 24, layout.playbackCard.top + 42, layout.playbackCard.right - 24, layout.playbackCard.top + 72 },
        gHeadingFont, kTextPrimary);
    DrawTextLine(dc, L"Video decoding pauses automatically when a fullscreen app or game covers the desktop.",
        RECT{ layout.playbackCard.left + 24, layout.playbackCard.top + 76, layout.playbackCard.right - 24, layout.playbackCard.top + 132 },
        gBodyFont, kTextSecondary, DT_LEFT | DT_TOP | DT_WORDBREAK);
    DrawTextLine(dc,
        gPaused ? L"Status: paused by a fullscreen app" : L"Status: monitoring the foreground window",
        RECT{ layout.playbackCard.left + 24, layout.playbackCard.top + 146, layout.playbackCard.right - 24, layout.playbackCard.top + 172 },
        gSmallFont, gPaused ? RGB(238, 198, 122) : RGB(145, 230, 177));

    DrawTextLine(dc, L"UPDATES",
        RECT{ layout.updateCard.left + 24, layout.updateCard.top + 16, layout.updateCard.right - 24, layout.updateCard.top + 40 },
        gCardTitleFont, kTextSecondary);
    DrawTextLine(dc, std::wstring(L"Version ") + kAppVersion,
        RECT{ layout.updateCard.left + 24, layout.updateCard.top + 42, layout.updateCard.right - 24, layout.updateCard.top + 72 },
        gHeadingFont, kTextPrimary);
    const COLORREF updateColor = gUpdateInfo.updateAvailable
        ? RGB(145, 230, 177)
        : kTextSecondary;
    DrawTextLine(dc, gUpdateStatusText,
        RECT{ layout.updateCard.left + 24, layout.updateCard.top + 76, layout.updateCard.right - 24, layout.updateCard.top + 116 },
        gBodyFont, updateColor, DT_LEFT | DT_TOP | DT_WORDBREAK);

    DrawTextLine(dc, std::wstring(L"LUMENWALL ") + kAppVersion + L"  /  SETTINGS",
        RECT{ kContentLeft, height - 32, right, height - 12 },
        gSmallFont, RGB(111, 120, 135));
}

void ClampSelectedPlaylist() {
    if (gPlaylists.empty()) {
        gSelectedPlaylistIndex = -1;
        gPlaylistItemsScroll = 0;
        gPlaylistItemsMaxScroll = 0;
        return;
    }
    gSelectedPlaylistIndex = std::clamp(gSelectedPlaylistIndex, 0, static_cast<int>(gPlaylists.size()) - 1);
}

struct PlaylistLayout {
    RECT playlistsCard{};
    RECT itemsCard{};
    RECT rotationCard{};
    RECT scheduleCard{};
};

PlaylistLayout GetPlaylistLayout(const RECT& client) {
    PlaylistLayout layout;
    const int left = kContentLeft;
    const int right = client.right - kContentRightPadding;
    const int top = 104;
    const int contentBottom = client.bottom - 46;
    const int columnGap = 14;
    const int verticalGap = 16;
    const int availableHeight = std::max(0, contentBottom - top);
    const int topHeight = std::clamp(((availableHeight - verticalGap) * 47) / 100, 224, 306);
    const int bottomTop = top + topHeight + verticalGap;
    const int bottomHeight = std::max(210, contentBottom - bottomTop);
    const int playlistsWidth = std::clamp(((right - left) * 36) / 100, 286, 320);

    layout.playlistsCard = { left, top, left + playlistsWidth, top + topHeight };
    layout.itemsCard = { layout.playlistsCard.right + columnGap, top, right, top + topHeight };

    const int bottomWidth = right - left;
    const int rotationWidth = ((bottomWidth - columnGap) * 56) / 100;
    layout.rotationCard = { left, bottomTop, left + rotationWidth, bottomTop + bottomHeight };
    layout.scheduleCard = { layout.rotationCard.right + columnGap, bottomTop, right, bottomTop + bottomHeight };
    return layout;
}

RECT GetPlaylistListRect(const PlaylistLayout& layout) {
    const RECT& card = layout.playlistsCard;
    return RECT{ card.left + 10, card.top + 40, card.right - 10, card.bottom - 46 };
}

RECT GetPlaylistRowRect(const PlaylistLayout& layout, size_t index) {
    const RECT list = GetPlaylistListRect(layout);
    const int y = list.top + static_cast<int>(index) * (kPlaylistRowHeight + kPlaylistRowGap) - gPlaylistListScroll;
    return RECT{ list.left, y, list.right, y + kPlaylistRowHeight };
}

void GetPlaylistActionRects(const PlaylistLayout& layout, RECT& newRect, RECT& renameRect, RECT& deleteRect) {
    const RECT& card = layout.playlistsCard;
    const int y = card.bottom - 42;
    const int left = card.left + 12;
    const int right = card.right - 12;
    const int gap = 6;
    const int width = (right - left - gap * 2) / 3;
    newRect = { left, y, left + width, y + 32 };
    renameRect = { newRect.right + gap, y, newRect.right + gap + width, y + 32 };
    deleteRect = { renameRect.right + gap, y, right, y + 32 };
}

RECT GetPlaylistItemsListRect(const PlaylistLayout& layout) {
    const RECT& card = layout.itemsCard;
    return RECT{ card.left + 10, card.top + 62, card.right - 10, card.bottom - 46 };
}

RECT GetPlaylistItemRowRect(const PlaylistLayout& layout, size_t index) {
    const RECT list = GetPlaylistItemsListRect(layout);
    const int y = list.top + static_cast<int>(index) * (kPlaylistItemRowHeight + kPlaylistItemRowGap) - gPlaylistItemsScroll;
    return RECT{ list.left, y, list.right, y + kPlaylistItemRowHeight };
}

void GetPlaylistItemButtonRects(const RECT& row, RECT& upRect, RECT& downRect, RECT& removeRect) {
    const int size = 24;
    const int right = row.right - 6;
    const int y = row.top + ((row.bottom - row.top) - size) / 2;
    removeRect = { right - size, y, right, y + size };
    downRect = { removeRect.left - 4 - size, y, removeRect.left - 4, y + size };
    upRect = { downRect.left - 4 - size, y, downRect.left - 4, y + size };
}

void GetPlaylistItemsActionRects(const PlaylistLayout& layout, RECT& addRect, RECT& activeRect) {
    const RECT& card = layout.itemsCard;
    const int y = card.bottom - 42;
    const int left = card.left + 12;
    const int right = card.right - 12;
    const int addWidth = std::clamp(((right - left) * 30) / 100, 112, 140);
    addRect = { left, y, left + addWidth, y + 32 };
    activeRect = { addRect.right + 8, y, right, y + 32 };
}

struct RotationLayout {
    RECT header{};
    RECT status{};
    RECT rotEnabled{};
    RECT shuffle{};
    RECT next{};
    RECT intervalLabel{};
    RECT intervalDown{};
    RECT intervalValue{};
    RECT intervalUp{};
    RECT nextInfo{};
    RECT info{};
};

RotationLayout GetRotationLayout(const PlaylistLayout& layout) {
    RotationLayout result;
    const RECT& card = layout.rotationCard;
    const int innerLeft = card.left + 16;
    const int innerRight = card.right - 16;
    const int gap = 8;
    const int rowY = card.top + 66;
    const int buttonHeight = 34;
    const int available = (innerRight - innerLeft) - gap * 2;
    const int rotWidth = (available * 42) / 100;
    const int shuffleWidth = (available * 32) / 100;
    result.header = { innerLeft, card.top + 12, innerRight, card.top + 32 };
    result.status = { innerLeft, card.top + 36, innerRight, card.top + 58 };
    result.rotEnabled = { innerLeft, rowY, innerLeft + rotWidth, rowY + buttonHeight };
    result.shuffle = { result.rotEnabled.right + gap, rowY, result.rotEnabled.right + gap + shuffleWidth, rowY + buttonHeight };
    result.next = { result.shuffle.right + gap, rowY, innerRight, rowY + buttonHeight };
    result.intervalLabel = { innerLeft, card.top + 112, innerRight, card.top + 130 };
    const int intervalY = card.top + 134;
    const int smallHeight = 32;
    result.intervalDown = { innerLeft, intervalY, innerLeft + 36, intervalY + smallHeight };
    result.intervalValue = { result.intervalDown.right + 6, intervalY, result.intervalDown.right + 6 + 150, intervalY + smallHeight };
    result.intervalUp = { result.intervalValue.right + 6, intervalY, result.intervalValue.right + 6 + 36, intervalY + smallHeight };
    result.nextInfo = { result.intervalUp.right + 10, intervalY, innerRight, intervalY + smallHeight };
    result.info = { innerLeft, card.bottom - 28, innerRight, card.bottom - 10 };
    return result;
}

struct ScheduleLayout {
    RECT header{};
    RECT status{};
    RECT toggle{};
    RECT startLabel{};
    RECT startValue{};
    RECT startDown{};
    RECT startUp{};
    RECT endLabel{};
    RECT endValue{};
    RECT endDown{};
    RECT endUp{};
    RECT daysLabel{};
    std::array<RECT, 7> dayButtons{};
};

ScheduleLayout GetScheduleLayout(const PlaylistLayout& layout) {
    ScheduleLayout result;
    const RECT& card = layout.scheduleCard;
    const int innerLeft = card.left + 16;
    const int innerRight = card.right - 16;
    const int rowHeight = 32;
    result.header = { innerLeft, card.top + 12, innerRight, card.top + 32 };
    result.status = { innerLeft, card.top + 36, innerRight, card.top + 58 };
    result.toggle = { innerLeft, card.top + 64, innerLeft + 160, card.top + 96 };

    auto timeRow = [&](int y, RECT& label, RECT& value, RECT& down, RECT& up) {
        label = { innerLeft, y, innerLeft + 48, y + rowHeight };
        value = { innerLeft + 52, y, innerLeft + 52 + 74, y + rowHeight };
        down = { value.right + 6, y, value.right + 6 + 32, y + rowHeight };
        up = { down.right + 5, y, down.right + 5 + 32, y + rowHeight };
    };
    timeRow(card.top + 104, result.startLabel, result.startValue, result.startDown, result.startUp);
    timeRow(card.top + 140, result.endLabel, result.endValue, result.endDown, result.endUp);

    result.daysLabel = { innerLeft, card.top + 178, innerRight, card.top + 194 };
    const int dayWidth = std::min(40, ((innerRight - innerLeft) - 6 * 4) / 7);
    for (int index = 0; index < 7; ++index) {
        const int x = innerLeft + index * (dayWidth + 4);
        result.dayButtons[static_cast<size_t>(index)] = { x, card.top + 196, x + dayWidth, card.top + 226 };
    }
    return result;
}

void UpdatePlaylistScrollLimits(const RECT& client) {
    ClampSelectedPlaylist();
    const PlaylistLayout layout = GetPlaylistLayout(client);

    const RECT listRect = GetPlaylistListRect(layout);
    const int listRows = static_cast<int>(gPlaylists.size());
    const int listContentHeight = listRows == 0 ? 0
        : listRows * kPlaylistRowHeight + (listRows - 1) * kPlaylistRowGap;
    const int listViewHeight = listRect.bottom - listRect.top;
    gPlaylistListMaxScroll = std::max(0, listContentHeight - listViewHeight);
    gPlaylistListScroll = std::clamp(gPlaylistListScroll, 0, gPlaylistListMaxScroll);

    const RECT itemsRect = GetPlaylistItemsListRect(layout);
    const int itemCount = (gSelectedPlaylistIndex >= 0 && gSelectedPlaylistIndex < static_cast<int>(gPlaylists.size()))
        ? static_cast<int>(gPlaylists[static_cast<size_t>(gSelectedPlaylistIndex)].items.size()) : 0;
    const int itemsContentHeight = itemCount == 0 ? 0
        : itemCount * kPlaylistItemRowHeight + (itemCount - 1) * kPlaylistItemRowGap;
    const int itemsViewHeight = itemsRect.bottom - itemsRect.top;
    gPlaylistItemsMaxScroll = std::max(0, itemsContentHeight - itemsViewHeight);
    gPlaylistItemsScroll = std::clamp(gPlaylistItemsScroll, 0, gPlaylistItemsMaxScroll);
}

PlaylistHit HitPlaylistView(const RECT& client, POINT point) {
    UpdatePlaylistScrollLimits(client);
    const PlaylistLayout layout = GetPlaylistLayout(client);

    const RECT listRect = GetPlaylistListRect(layout);
    if (PtInRect(&listRect, point)) {
        for (size_t index = 0; index < gPlaylists.size(); ++index) {
            const RECT row = GetPlaylistRowRect(layout, index);
            if (PtInRect(&row, point)) {
                PlaylistHit hit;
                hit.playlistIndex = static_cast<int>(index);
                hit.kind = PlaylistHitKind::PlaylistRow;
                return hit;
            }
        }
    }

    const RECT itemsRect = GetPlaylistItemsListRect(layout);
    if (gSelectedPlaylistIndex >= 0 && gSelectedPlaylistIndex < static_cast<int>(gPlaylists.size()) &&
        PtInRect(&itemsRect, point)) {
        const Playlist& playlist = gPlaylists[static_cast<size_t>(gSelectedPlaylistIndex)];
        for (size_t index = 0; index < playlist.items.size(); ++index) {
            const RECT row = GetPlaylistItemRowRect(layout, index);
            if (!PtInRect(&row, point)) continue;
            RECT upRect{};
            RECT downRect{};
            RECT removeRect{};
            GetPlaylistItemButtonRects(row, upRect, downRect, removeRect);
            PlaylistHit hit;
            hit.playlistIndex = gSelectedPlaylistIndex;
            hit.itemIndex = static_cast<int>(index);
            if (PtInRect(&upRect, point)) {
                hit.kind = PlaylistHitKind::ItemUp;
            } else if (PtInRect(&downRect, point)) {
                hit.kind = PlaylistHitKind::ItemDown;
            } else if (PtInRect(&removeRect, point)) {
                hit.kind = PlaylistHitKind::ItemRemove;
            } else {
                hit.kind = PlaylistHitKind::ItemRow;
            }
            return hit;
        }
    }
    return {};
}

std::wstring RotationStatusText(COLORREF& color) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    const bool inWindow = !gRotation.scheduleEnabled ||
        IsWithinSchedule(gRotation, MinuteOfDayFromSystemTime(now), now.wDayOfWeek);
    const int activeIndex = FindActivePlaylistIndex();

    if (!gRotation.enabled) {
        color = kTextSecondary;
        if (gPlaylists.empty()) return L"Create a playlist, add wallpapers, then turn rotation on.";
        if (activeIndex < 0) return L"Rotation is off. Select a playlist with \"Use for rotation\".";
        return L"Rotation is off. Turn it on to cycle the active playlist automatically.";
    }
    if (gPlaylists.empty()) {
        color = kWarningText;
        return L"Create a playlist to start rotating wallpapers.";
    }
    if (activeIndex < 0) {
        color = kWarningText;
        return L"No playlist selected for rotation. Use \"Use for rotation\".";
    }
    const Playlist& playlist = gPlaylists[static_cast<size_t>(activeIndex)];
    if (playlist.items.empty()) {
        color = kWarningText;
        return L"Active playlist \"" + playlist.name + L"\" is empty. Add wallpapers to it.";
    }
    if (!inWindow) {
        color = kWarningText;
        return L"Schedule active - rotation is paused outside the scheduled window.";
    }
    color = RGB(145, 230, 177);
    std::wstring text = L"Active playlist: \"" + playlist.name + L"\"";
    if (gRotation.scheduleEnabled) text += L" (inside schedule)";
    return text;
}

std::wstring ScheduleStatusText(COLORREF& color) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    if (!gRotation.scheduleEnabled) {
        color = kTextSecondary;
        return L"Schedule is off - rotation can run at any time.";
    }
    if (gRotation.scheduleDaysMask == 0) {
        color = kWarningText;
        return L"No days selected - rotation stays paused.";
    }
    const int minute = MinuteOfDayFromSystemTime(now);
    const bool inWindow = IsWithinSchedule(gRotation, minute, now.wDayOfWeek);
    const std::wstring range = FormatTimeOfDay(gRotation.scheduleStartMinutes) + L" - " +
        FormatTimeOfDay(gRotation.scheduleEndMinutes);
    if (inWindow) {
        color = RGB(145, 230, 177);
        return L"Inside schedule (" + range + L") - rotation allowed.";
    }
    color = kWarningText;
    return L"Outside schedule (" + range + L") - rotation paused.";
}

void DrawPlaylistScrollbar(HDC dc, const RECT& viewRect, int scroll, int maxScroll) {
    const int trackHeight = viewRect.bottom - viewRect.top;
    if (maxScroll <= 0 || trackHeight <= 0) return;
    const int thumbHeight = std::max(28, trackHeight * trackHeight / (trackHeight + maxScroll));
    const int thumbTop = viewRect.top +
        (trackHeight - thumbHeight) * std::min(scroll, maxScroll) / maxScroll;
    RECT track{ viewRect.right + 2, viewRect.top, viewRect.right + 5, viewRect.bottom };
    RECT thumb{ track.left, thumbTop, track.right, thumbTop + thumbHeight };
    HBRUSH trackBrush = CreateSolidBrush(RGB(31, 35, 44));
    FillRect(dc, &track, trackBrush);
    DeleteObject(trackBrush);
    HBRUSH thumbBrush = CreateSolidBrush(RGB(78, 91, 114));
    FillRect(dc, &thumb, thumbBrush);
    DeleteObject(thumbBrush);
}

void DrawPlaylist(HDC dc, const RECT& client) {
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    UpdatePlaylistScrollLimits(client);
    const PlaylistLayout layout = GetPlaylistLayout(client);

    DrawTextLine(dc, L"Playlists & rotation", RECT{ kContentLeft, 22, width - 220, 58 },
        gHeadingFont, kTextPrimary);
    DrawTextLine(dc, L"Build playlists, rotate wallpapers on a timer and limit rotation to a schedule.",
        RECT{ kContentLeft, 60, width - kContentRightPadding, 86 }, gBodyFont, kTextSecondary);

    DrawRoundedPanel(dc, layout.playlistsCard, kCardBackground, kCardBorder, 14);
    DrawRoundedPanel(dc, layout.itemsCard, kCardBackground, kCardBorder, 14);
    DrawRoundedPanel(dc, layout.rotationCard, kCardBackground, kCardBorder, 14);
    DrawRoundedPanel(dc, layout.scheduleCard, kCardBackground, kCardBorder, 14);

    const RECT& playlistsCard = layout.playlistsCard;
    DrawTextLine(dc, L"PLAYLISTS", RECT{ playlistsCard.left + 16, playlistsCard.top + 12, playlistsCard.right - 16, playlistsCard.top + 32 },
        gCardTitleFont, kTextSecondary);
    const RECT playlistListRect = GetPlaylistListRect(layout);
    const int activeIndex = FindActivePlaylistIndex();
    const int playlistSaved = SaveDC(dc);
    if (playlistSaved) {
        IntersectClipRect(dc, playlistListRect.left, playlistListRect.top,
            playlistListRect.right, playlistListRect.bottom);
        if (gPlaylists.empty()) {
            DrawTextLine(dc, L"No playlists yet.",
                RECT{ playlistListRect.left, playlistListRect.top, playlistListRect.right, playlistListRect.top + 60 },
                gBodyFont, kTextSecondary, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            DrawTextLine(dc, L"Use New to create your first playlist.",
                RECT{ playlistListRect.left, playlistListRect.top + 36, playlistListRect.right, playlistListRect.top + 60 },
                gSmallFont, kTextSecondary, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        for (size_t index = 0; index < gPlaylists.size(); ++index) {
            const RECT row = GetPlaylistRowRect(layout, index);
            if (row.bottom < playlistListRect.top || row.top > playlistListRect.bottom) continue;
            const bool selected = static_cast<int>(index) == gSelectedPlaylistIndex;
            const bool hovered = gHoveredPlaylistHit.kind == PlaylistHitKind::PlaylistRow &&
                gHoveredPlaylistHit.playlistIndex == static_cast<int>(index);
            const COLORREF fill = selected ? RGB(35, 45, 63) : RGB(25, 29, 36);
            const COLORREF border = selected ? kAccent : (hovered ? RGB(74, 84, 102) : kCardBorder);
            DrawRoundedPanel(dc, row, fill, border, 8);

            const bool active = static_cast<int>(index) == activeIndex;
            RECT nameRect{ row.left + 12, row.top, row.right - (active ? 80 : 10), row.bottom };
            DrawTextLine(dc, gPlaylists[index].name, nameRect, gBodyFont,
                selected ? kTextPrimary : kTextSecondary);
            if (active) {
                RECT badge{ row.right - 72, row.top + 9, row.right - 8, row.bottom - 9 };
                DrawRoundedPanel(dc, badge, RGB(31, 65, 51), RGB(42, 91, 68), 7);
                DrawTextLine(dc, L"ROTATE", badge, gSmallFont, RGB(145, 230, 177),
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
        }
        RestoreDC(dc, playlistSaved);
    }
    DrawPlaylistScrollbar(dc, playlistListRect, gPlaylistListScroll, gPlaylistListMaxScroll);

    const RECT& itemsCard = layout.itemsCard;
    DrawTextLine(dc, L"WALLPAPERS IN PLAYLIST",
        RECT{ itemsCard.left + 16, itemsCard.top + 10, itemsCard.right - 16, itemsCard.top + 28 },
        gCardTitleFont, kTextSecondary);
    const Playlist* selectedPlaylist = (gSelectedPlaylistIndex >= 0 &&
        gSelectedPlaylistIndex < static_cast<int>(gPlaylists.size()))
        ? &gPlaylists[static_cast<size_t>(gSelectedPlaylistIndex)] : nullptr;
    DrawTextLine(dc, selectedPlaylist ? selectedPlaylist->name : L"No playlist selected",
        RECT{ itemsCard.left + 16, itemsCard.top + 28, itemsCard.right - 16, itemsCard.top + 56 },
        gHeadingFont, selectedPlaylist ? kTextPrimary : kTextSecondary);

    const RECT itemsListRect = GetPlaylistItemsListRect(layout);
    const int itemsSaved = SaveDC(dc);
    if (itemsSaved) {
        IntersectClipRect(dc, itemsListRect.left, itemsListRect.top,
            itemsListRect.right, itemsListRect.bottom);
        if (!selectedPlaylist) {
            DrawTextLine(dc, L"Create or select a playlist to manage its wallpapers.",
                itemsListRect, gBodyFont, kTextSecondary, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else if (selectedPlaylist->items.empty()) {
            DrawTextLine(dc, L"This playlist is empty.",
                RECT{ itemsListRect.left, itemsListRect.top + 24, itemsListRect.right, itemsListRect.top + 56 },
                gBodyFont, kTextSecondary, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            DrawTextLine(dc, L"Use Add wallpapers to add wallpapers from your library.",
                RECT{ itemsListRect.left, itemsListRect.top + 56, itemsListRect.right, itemsListRect.top + 80 },
                gSmallFont, kTextSecondary, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        if (selectedPlaylist) {
            for (size_t index = 0; index < selectedPlaylist->items.size(); ++index) {
                const RECT row = GetPlaylistItemRowRect(layout, index);
                if (row.bottom < itemsListRect.top || row.top > itemsListRect.bottom) continue;
                const std::wstring& path = selectedPlaylist->items[index];
                const bool current = !gCurrentWallpaper.empty() &&
                    _wcsicmp(gCurrentWallpaper.c_str(), path.c_str()) == 0;
                const bool missing = !IsAvailablePlaylistItem(path);
                const bool hoveredItem = gHoveredPlaylistHit.playlistIndex == gSelectedPlaylistIndex &&
                    gHoveredPlaylistHit.itemIndex == static_cast<int>(index);
                const COLORREF border = current ? kAccent
                    : ((hoveredItem && gHoveredPlaylistHit.kind == PlaylistHitKind::ItemRow) ? RGB(74, 84, 102) : kCardBorder);
                DrawRoundedPanel(dc, row, RGB(24, 28, 35), border, 8);

                RECT thumb{ row.left + 6, row.top + 4, row.left + 62, row.bottom - 4 };
                HBRUSH darkBrush = CreateSolidBrush(kInputBackground);
                FillRect(dc, &thumb, darkBrush);
                DeleteObject(darkBrush);

                HBITMAP thumbnail = nullptr;
                bool isVideo = IsVideoFilePath(path);
                for (const LibraryItem& libraryItem : gLibrary) {
                    if (_wcsicmp(libraryItem.path.c_str(), path.c_str()) == 0) {
                        thumbnail = libraryItem.thumbnail;
                        isVideo = libraryItem.isVideo;
                        break;
                    }
                }
                if (thumbnail) {
                    const int thumbSaved = SaveDC(dc);
                    if (thumbSaved) {
                        IntersectClipRect(dc, thumb.left, thumb.top, thumb.right, thumb.bottom);
                        DrawBitmapCover(dc, thumbnail, thumb);
                        RestoreDC(dc, thumbSaved);
                    }
                } else {
                    DrawTextLine(dc, isVideo ? L"VIDEO" : L"IMAGE", thumb, gSmallFont, kTextSecondary,
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                }

                RECT upRect{};
                RECT downRect{};
                RECT removeRect{};
                GetPlaylistItemButtonRects(row, upRect, downRect, removeRect);
                auto drawRowButton = [&](const RECT& rect, const wchar_t* glyph, bool enabled,
                    bool hovered, bool danger) {
                    COLORREF fill = RGB(39, 46, 57);
                    COLORREF buttonBorder = kCardBorder;
                    COLORREF textColor = enabled ? kTextPrimary : RGB(91, 99, 113);
                    if (enabled && hovered) {
                        fill = danger ? kDanger : kButtonSecondary;
                        buttonBorder = danger ? RGB(224, 96, 107) : kAccent;
                        textColor = RGB(255, 255, 255);
                    } else if (!enabled && danger) {
                        textColor = RGB(91, 99, 113);
                    } else if (danger) {
                        textColor = kDangerText;
                    }
                    DrawRoundedPanel(dc, rect, fill, buttonBorder, 6);
                    DrawTextLine(dc, glyph, rect, gSmallFont, textColor,
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                };
                const int lastIndex = static_cast<int>(selectedPlaylist->items.size()) - 1;
                drawRowButton(upRect, L"\u2191", index > 0,
                    hoveredItem && gHoveredPlaylistHit.kind == PlaylistHitKind::ItemUp, false);
                drawRowButton(downRect, L"\u2193", static_cast<int>(index) < lastIndex,
                    hoveredItem && gHoveredPlaylistHit.kind == PlaylistHitKind::ItemDown, false);
                drawRowButton(removeRect, L"\u00D7", true,
                    hoveredItem && gHoveredPlaylistHit.kind == PlaylistHitKind::ItemRemove, true);

                std::wstring label = FileNameFromPath(path);
                if (missing) label += L"  (missing)";
                RECT nameRect{ thumb.right + 10, row.top, upRect.left - 8, row.bottom };
                DrawTextLine(dc, label, nameRect, gBodyFont,
                    missing ? kWarningText : (current ? kTextPrimary : kTextSecondary));
            }
        }
        RestoreDC(dc, itemsSaved);
    }
    DrawPlaylistScrollbar(dc, itemsListRect, gPlaylistItemsScroll, gPlaylistItemsMaxScroll);

    const RotationLayout rotationLayout = GetRotationLayout(layout);
    DrawTextLine(dc, L"AUTOMATIC ROTATION", rotationLayout.header, gCardTitleFont, kTextSecondary);
    COLORREF rotationStatusColor = kTextSecondary;
    const std::wstring rotationStatus = RotationStatusText(rotationStatusColor);
    DrawTextLine(dc, rotationStatus, rotationLayout.status, gSmallFont, rotationStatusColor);
    DrawTextLine(dc, L"ROTATION INTERVAL", rotationLayout.intervalLabel, gCardTitleFont, kTextSecondary);
    DrawRoundedPanel(dc, rotationLayout.intervalValue, kInputBackground, kCardBorder, 8);
    DrawTextLine(dc, FormatIntervalLabel(gRotation.intervalMinutes), rotationLayout.intervalValue,
        gBodyFont, kTextPrimary, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    std::wstring nextText;
    if (gRotation.enabled) {
        SYSTEMTIME now{};
        GetLocalTime(&now);
        const bool inWindow = !gRotation.scheduleEnabled ||
            IsWithinSchedule(gRotation, MinuteOfDayFromSystemTime(now), now.wDayOfWeek);
        if (!inWindow) {
            nextText = L"Paused";
        } else if (gNextRotationAt != 0) {
            const ULONGLONG nowTick = GetTickCount64();
            const ULONGLONG remaining = gNextRotationAt > nowTick ? gNextRotationAt - nowTick : 0;
            const int minutesAhead = static_cast<int>((remaining + 30000) / 60000);
            const int nextMinute = AdjustMinutesOfDay(MinuteOfDayFromSystemTime(now) + minutesAhead, 0);
            nextText = L"Next " + FormatTimeOfDay(nextMinute);
        }
    }
    if (!nextText.empty()) {
        DrawTextLine(dc, nextText, rotationLayout.nextInfo, gSmallFont, kTextSecondary,
            DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    DrawTextLine(dc, L"Each rotation picks the next available wallpaper in the playlist.",
        rotationLayout.info, gSmallFont, kTextSecondary);

    const ScheduleLayout scheduleLayout = GetScheduleLayout(layout);
    DrawTextLine(dc, L"SCHEDULE", scheduleLayout.header, gCardTitleFont, kTextSecondary);
    COLORREF scheduleColor = kTextSecondary;
    const std::wstring scheduleStatus = ScheduleStatusText(scheduleColor);
    DrawTextLine(dc, scheduleStatus, scheduleLayout.status, gSmallFont, scheduleColor);
    DrawTextLine(dc, L"Start", scheduleLayout.startLabel, gBodyFont, kTextSecondary);
    DrawRoundedPanel(dc, scheduleLayout.startValue, kInputBackground, kCardBorder, 8);
    DrawTextLine(dc, FormatTimeOfDay(gRotation.scheduleStartMinutes), scheduleLayout.startValue,
        gBodyFont, kTextPrimary, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    DrawTextLine(dc, L"End", scheduleLayout.endLabel, gBodyFont, kTextSecondary);
    DrawRoundedPanel(dc, scheduleLayout.endValue, kInputBackground, kCardBorder, 8);
    DrawTextLine(dc, FormatTimeOfDay(gRotation.scheduleEndMinutes), scheduleLayout.endValue,
        gBodyFont, kTextPrimary, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    DrawTextLine(dc, L"DAYS   " + FormatDaysLabel(gRotation.scheduleDaysMask),
        scheduleLayout.daysLabel, gCardTitleFont, kTextSecondary);

    DrawTextLine(dc, std::wstring(L"LUMENWALL ") + kAppVersion + L"  /  PLAYLISTS & ROTATION",
        RECT{ kContentLeft, height - 32, width - kContentRightPadding, height - 12 },
        gSmallFont, RGB(111, 120, 135));
}

void DrawMainWindow(HDC dc, const RECT& client) {
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    if (width <= 0 || height <= 0) return;
    RECT background{ 0, 0, width, height };
    HBRUSH backgroundBrush = CreateSolidBrush(kWindowBackground);
    FillRect(dc, &background, backgroundBrush);
    DeleteObject(backgroundBrush);

    DrawSidebar(dc, client);
    if (gCurrentView == View::Overview) {
        DrawOverview(dc, client);
    } else if (gCurrentView == View::Library) {
        DrawLibrary(dc, client);
    } else if (gCurrentView == View::Playlist) {
        DrawPlaylist(dc, client);
    } else {
        DrawSettings(dc, client);
    }
}

std::wstring ButtonLabel(UINT id) {
    switch (id) {
    case kButtonChooseImage:
        return gCurrentView == View::Library ? L"Add wallpaper" : L"Choose wallpaper";
    case kButtonOpenLibrary:
        return L"Open library";
    case kButtonOpenSettings:
        return L"Open settings folder";
    case kButtonOpenLibraryFolder:
        return L"Open library folder";
    case kButtonFill:
        return L"Fill (crop)";
    case kButtonFit:
        return L"Fit (black bars)";
    case kButtonStartup:
        return gStartupEnabled ? L"Launch with Windows: On" : L"Launch with Windows: Off";
    case kButtonUpdateCheck:
        return gUpdateChecking ? L"Checking..." : L"Check for updates";
    case kButtonUpdateInstall:
        if (gUpdateInstalling) return L"Installing...";
        if (!gUpdateInfo.exeUrl.empty() || !gUpdateInfo.setupUrl.empty()) {
            return L"Install v" + gUpdateInfo.latestVersion;
        }
        return L"Open release";
    case kButtonUpdateAuto:
        return gAutoUpdateCheck ? L"Auto-check updates: On" : L"Auto-check updates: Off";
    case kButtonMuteAudio:
        return gMuted ? L"Audio: Muted" : L"Audio: On";
    case kButtonPlaylistNew:
        return L"New";
    case kButtonPlaylistRename:
        return L"Rename";
    case kButtonPlaylistDelete:
        return L"Delete";
    case kButtonPlaylistAdd:
        return L"Add wallpapers";
    case kButtonPlaylistActive:
        return IsSelectedPlaylistActive() ? L"Use for rotation: On" : L"Use for rotation: Off";
    case kButtonRotationEnabled:
        return gRotation.enabled ? L"Rotation: On" : L"Rotation: Off";
    case kButtonRotationShuffle:
        return gRotation.shuffle ? L"Shuffle: On" : L"Shuffle: Off";
    case kButtonScheduleEnabled:
        return gRotation.scheduleEnabled ? L"Schedule: On" : L"Schedule: Off";
    case kButtonRotationNext:
        return L"Next";
    case kButtonIntervalDown:
    case kButtonStartDown:
    case kButtonEndDown:
        return L"\u2212";
    case kButtonIntervalUp:
    case kButtonStartUp:
    case kButtonEndUp:
        return L"+";
    default:
        if (id >= kButtonDayMon && id <= kButtonDaySun) {
            return kDayLabels[id - kButtonDayMon];
        }
        return L"";
    }
}

void DrawOwnerButton(const DRAWITEMSTRUCT* item) {
    if (!item || item->CtlType != ODT_BUTTON) return;

    const UINT id = item->CtlID;
    const bool dayButton = id >= kButtonDayMon && id <= kButtonDaySun;
    const bool primary = id == kButtonChooseImage || id == kButtonPlaylistNew ||
        id == kButtonPlaylistAdd || id == kButtonRotationNext || id == kButtonUpdateInstall;
    const bool toggle = id == kButtonFill || id == kButtonFit || id == kButtonStartup ||
        id == kButtonUpdateAuto || id == kButtonMuteAudio || id == kButtonPlaylistActive || id == kButtonRotationEnabled ||
        id == kButtonRotationShuffle || id == kButtonScheduleEnabled || dayButton;
    const bool selected =
        (id == kButtonFill && gFitMode == FitMode::Fill) ||
        (id == kButtonFit && gFitMode == FitMode::Fit) ||
        (id == kButtonStartup && gStartupEnabled) ||
        (id == kButtonUpdateAuto && gAutoUpdateCheck) ||
        (id == kButtonMuteAudio && gMuted) ||
        (id == kButtonPlaylistActive && IsSelectedPlaylistActive()) ||
        (id == kButtonRotationEnabled && gRotation.enabled) ||
        (id == kButtonRotationShuffle && gRotation.shuffle) ||
        (id == kButtonScheduleEnabled && gRotation.scheduleEnabled) ||
        (dayButton && (gRotation.scheduleDaysMask & (1u << (id - kButtonDayMon))) != 0);

    ButtonTone tone = (primary || (toggle && selected)) ? ButtonTone::Primary : ButtonTone::Secondary;
    if (id == kButtonPlaylistDelete) tone = ButtonTone::Danger;
    const bool onWindowBackground =
        (id == kButtonChooseImage && gCurrentView == View::Library) ||
        id == kButtonOpenSettings || id == kButtonOpenLibraryFolder;
    DrawStyledButton(item, ButtonLabel(id),
        onWindowBackground ? kWindowBackground : kCardBackground, tone);
}

void LayoutControls(HWND window) {
    if (!window) return;
    RECT client{};
    GetClientRect(window, &client);
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;

    const bool overview = gCurrentView == View::Overview;
    const bool library = gCurrentView == View::Library;
    const bool playlist = gCurrentView == View::Playlist;
    const bool settings = gCurrentView == View::Settings;

    auto place = [](HWND control, bool visible, int x, int y, int w, int h) {
        if (!control) return;
        ShowWindow(control, visible ? SW_SHOW : SW_HIDE);
        MoveWindow(control, x, y, w, h, TRUE);
        InvalidateRect(control, nullptr, TRUE);
    };

    if (overview) {
        RECT hero{};
        RECT renderCard{};
        RECT playbackCard{};
        GetOverviewMetrics(client, hero, renderCard, playbackCard);
        const int buttonY = hero.bottom - 58;
        place(gChooseButton, true, hero.left + 28, buttonY, 178, 42);
        place(gLibraryButton, true, hero.left + 28 + 178 + 12, buttonY, 150, 42);
    } else if (library) {
        place(gChooseButton, true, width - kContentRightPadding - 178, 20, 178, 42);
        place(gLibraryButton, false, 0, 0, 0, 0);
    } else {
        place(gChooseButton, false, 0, 0, 0, 0);
        place(gLibraryButton, false, 0, 0, 0, 0);
    }

    auto placeRect = [&](HWND control, const RECT& rect, bool visible) {
        place(control, visible, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top);
    };

    const SettingsLayout settingsLayout = GetSettingsLayout(client);
    placeRect(gFillButton, settingsLayout.fillButton, settings);
    placeRect(gFitButton, settingsLayout.fitButton, settings);
    placeRect(gStartupButton, settingsLayout.startupButton, settings);
    placeRect(gUpdateCheckButton, settingsLayout.updateCheckButton, settings);
    placeRect(gUpdateInstallButton, settingsLayout.updateInstallButton,
        settings && gUpdateInfo.updateAvailable);
    placeRect(gUpdateAutoButton, settingsLayout.updateAutoButton, settings);
    placeRect(gMuteButton, settingsLayout.muteButton, settings);
    placeRect(gSettingsButton, settingsLayout.settingsFolderButton, settings);
    placeRect(gLibraryFolderButton, settingsLayout.libraryFolderButton, settings);

    if (playlist) {
        const PlaylistLayout layout = GetPlaylistLayout(client);
        RECT newRect{};
        RECT renameRect{};
        RECT deleteRect{};
        GetPlaylistActionRects(layout, newRect, renameRect, deleteRect);
        placeRect(gPlaylistNewButton, newRect, true);
        placeRect(gPlaylistRenameButton, renameRect, true);
        placeRect(gPlaylistDeleteButton, deleteRect, true);

        RECT addRect{};
        RECT activeRect{};
        GetPlaylistItemsActionRects(layout, addRect, activeRect);
        placeRect(gPlaylistAddButton, addRect, true);
        placeRect(gPlaylistActiveButton, activeRect, true);

        const RotationLayout rotationLayout = GetRotationLayout(layout);
        placeRect(gRotationEnabledButton, rotationLayout.rotEnabled, true);
        placeRect(gRotationShuffleButton, rotationLayout.shuffle, true);
        placeRect(gRotationNextButton, rotationLayout.next, true);
        placeRect(gIntervalDownButton, rotationLayout.intervalDown, true);
        placeRect(gIntervalUpButton, rotationLayout.intervalUp, true);

        const ScheduleLayout scheduleLayout = GetScheduleLayout(layout);
        placeRect(gScheduleEnabledButton, scheduleLayout.toggle, true);
        placeRect(gStartDownButton, scheduleLayout.startDown, true);
        placeRect(gStartUpButton, scheduleLayout.startUp, true);
        placeRect(gEndDownButton, scheduleLayout.endDown, true);
        placeRect(gEndUpButton, scheduleLayout.endUp, true);
        for (size_t index = 0; index < gDayButtons.size(); ++index) {
            placeRect(gDayButtons[index], scheduleLayout.dayButtons[index], true);
        }
    } else {
        place(gPlaylistNewButton, false, 0, 0, 0, 0);
        place(gPlaylistRenameButton, false, 0, 0, 0, 0);
        place(gPlaylistDeleteButton, false, 0, 0, 0, 0);
        place(gPlaylistAddButton, false, 0, 0, 0, 0);
        place(gPlaylistActiveButton, false, 0, 0, 0, 0);
        place(gRotationEnabledButton, false, 0, 0, 0, 0);
        place(gRotationShuffleButton, false, 0, 0, 0, 0);
        place(gRotationNextButton, false, 0, 0, 0, 0);
        place(gIntervalDownButton, false, 0, 0, 0, 0);
        place(gIntervalUpButton, false, 0, 0, 0, 0);
        place(gScheduleEnabledButton, false, 0, 0, 0, 0);
        place(gStartDownButton, false, 0, 0, 0, 0);
        place(gStartUpButton, false, 0, 0, 0, 0);
        place(gEndDownButton, false, 0, 0, 0, 0);
        place(gEndUpButton, false, 0, 0, 0, 0);
        for (HWND& button : gDayButtons) place(button, false, 0, 0, 0, 0);
    }
    (void)height;
}

void InvalidatePlaylistControls() {
    HWND buttons[] = {
        gPlaylistNewButton, gPlaylistRenameButton, gPlaylistDeleteButton,
        gPlaylistAddButton, gPlaylistActiveButton, gRotationEnabledButton,
        gRotationShuffleButton, gScheduleEnabledButton, gRotationNextButton,
        gIntervalDownButton, gIntervalUpButton, gStartDownButton, gStartUpButton,
        gEndDownButton, gEndUpButton, gDayButtons[0], gDayButtons[1], gDayButtons[2],
        gDayButtons[3], gDayButtons[4], gDayButtons[5], gDayButtons[6]
    };
    for (HWND button : buttons) {
        if (button) InvalidateRect(button, nullptr, TRUE);
    }
    if (gMainWindow) InvalidateRect(gMainWindow, nullptr, FALSE);
}

void SetView(View view) {
    if (gCurrentView == view) return;
    gCurrentView = view;
    gHoveredLibraryHit = {};
    gHoveredPlaylistHit = {};
    if (view == View::Library || view == View::Playlist) {
        RefreshLibrary(gLibrary);
    }
    if (view == View::Playlist) {
        ClampSelectedPlaylist();
    }
    if (gMainWindow) {
        LayoutControls(gMainWindow);
        InvalidateRect(gMainWindow, nullptr, FALSE);
        if (gChooseButton) InvalidateRect(gChooseButton, nullptr, TRUE);
        InvalidatePlaylistControls();
    }
}

void ShowMainWindow() {
    if (!gMainWindow || !IsWindow(gMainWindow)) return;
    ShowWindow(gMainWindow, SW_SHOWNORMAL);
    SetForegroundWindow(gMainWindow);
    UpdateWindow(gMainWindow);
}

void ShowTrayMenu(HWND window) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING, kCommandOpen, L"Open LumenWall");
    AppendMenuW(menu, MF_STRING, kCommandChooseImage, L"Choose wallpaper...");
    AppendMenuW(menu, MF_STRING, kCommandOpenLibrary, L"Open library");
    AppendMenuW(menu, MF_STRING, kCommandOpenSettings, L"Open settings folder");
    AppendMenuW(menu, MF_STRING, kCommandCheckUpdates, L"Check for updates...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCommandExit, L"Exit LumenWall");

    POINT cursor{};
    GetCursorPos(&cursor);
    SetForegroundWindow(window);
    const UINT command = TrackPopupMenu(menu,
        TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
        cursor.x, cursor.y, 0, window, nullptr);
    DestroyMenu(menu);
    PostMessageW(window, WM_NULL, 0, 0);
    if (command != 0) PostMessageW(window, WM_COMMAND, command, 0);
}

void DestroyAppIcons() {
    if (gAppSmallIcon) DestroyIcon(gAppSmallIcon);
    if (gAppLargeIcon && gAppLargeIcon != gAppSmallIcon) DestroyIcon(gAppLargeIcon);
    gAppSmallIcon = nullptr;
    gAppLargeIcon = nullptr;
}

void AddTrayIcon(HWND window) {
    gTrayIcon = {};
    gTrayIcon.cbSize = sizeof(gTrayIcon);
    gTrayIcon.hWnd = window;
    gTrayIcon.uID = kTrayIconId;
    gTrayIcon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    gTrayIcon.uCallbackMessage = kTrayMessage;
    gTrayIcon.hIcon = gAppSmallIcon ? gAppSmallIcon : LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(gTrayIcon.szTip, L"LumenWall - lightweight desktop wallpaper");
    Shell_NotifyIconW(NIM_ADD, &gTrayIcon);
}

void RemoveTrayIcon() {
    if (gTrayIcon.hWnd) Shell_NotifyIconW(NIM_DELETE, &gTrayIcon);
    gTrayIcon = {};
}

void SetFitMode(FitMode mode) {
    gFitMode = mode;
    SaveFitModeSetting(mode);
    gWallpaper.SetFitMode(mode);
    if (gFillButton) InvalidateRect(gFillButton, nullptr, TRUE);
    if (gFitButton) InvalidateRect(gFitButton, nullptr, TRUE);
    if (gMainWindow) InvalidateRect(gMainWindow, nullptr, FALSE);
}

std::vector<std::wstring> PlaylistNamesExcept(int ignoreIndex) {
    std::vector<std::wstring> names;
    names.reserve(gPlaylists.size());
    for (int index = 0; index < static_cast<int>(gPlaylists.size()); ++index) {
        if (index == ignoreIndex) continue;
        names.push_back(gPlaylists[static_cast<size_t>(index)].name);
    }
    return names;
}

void NewPlaylist() {
    if (!gMainWindow) return;
    std::wstring name;
    if (!PromptForPlaylistName(gMainWindow, L"New playlist", L"NEW PLAYLIST",
        L"Give this playlist a name. You can add wallpapers after creating it.",
        L"Create", L"", PlaylistNamesExcept(-1), name)) {
        return;
    }

    Playlist playlist;
    playlist.id = GeneratePlaylistId();
    playlist.name = name;
    gPlaylists.push_back(std::move(playlist));
    gSelectedPlaylistIndex = static_cast<int>(gPlaylists.size()) - 1;
    gPlaylistItemsScroll = 0;

    if (FindActivePlaylistIndex() < 0) {
        gRotation.activePlaylistId = gPlaylists.back().id;
        SaveRotationSettings();
        ResetRotationRuntime();
    }
    SavePlaylistsFile();

    RECT client{};
    GetClientRect(gMainWindow, &client);
    UpdatePlaylistScrollLimits(client);
    gPlaylistListScroll = gPlaylistListMaxScroll;
    InvalidatePlaylistControls();
}

void RenameSelectedPlaylist() {
    if (!gMainWindow) return;
    ClampSelectedPlaylist();
    if (gSelectedPlaylistIndex < 0) return;
    const int index = gSelectedPlaylistIndex;
    std::wstring name;
    if (!PromptForPlaylistName(gMainWindow, L"Rename playlist", L"RENAME PLAYLIST",
        L"Choose a new name for this playlist.", L"Save",
        gPlaylists[static_cast<size_t>(index)].name, PlaylistNamesExcept(index), name)) {
        return;
    }
    gPlaylists[static_cast<size_t>(index)].name = name;
    SavePlaylistsFile();
    InvalidatePlaylistControls();
}

void DeleteSelectedPlaylist() {
    if (!gMainWindow) return;
    ClampSelectedPlaylist();
    if (gSelectedPlaylistIndex < 0) return;
    const int index = gSelectedPlaylistIndex;
    const std::wstring name = gPlaylists[static_cast<size_t>(index)].name;
    const bool wasActive = IsSelectedPlaylistActive();
    const std::wstring warning = wasActive
        ? L"This is the active rotation playlist. Rotation will move to another playlist if one exists."
        : L"";
    if (!ConfirmDarkDialog(gMainWindow, L"Delete playlist", L"DELETE PLAYLIST",
        L"\"" + name + L"\" will be removed from your playlists. Your library wallpapers are not deleted.",
        warning, L"Delete")) {
        return;
    }

    gPlaylists.erase(gPlaylists.begin() + index);
    if (wasActive) {
        if (gPlaylists.empty()) {
            gRotation.activePlaylistId.clear();
        } else {
            const int nextIndex = std::min(index, static_cast<int>(gPlaylists.size()) - 1);
            gRotation.activePlaylistId = gPlaylists[static_cast<size_t>(nextIndex)].id;
        }
        SaveRotationSettings();
        ResetRotationRuntime();
    }
    if (gPlaylists.empty()) {
        gSelectedPlaylistIndex = -1;
    } else {
        gSelectedPlaylistIndex = std::min(index, static_cast<int>(gPlaylists.size()) - 1);
    }
    gPlaylistItemsScroll = 0;
    SavePlaylistsFile();
    if (gMainWindow) {
        RECT client{};
        GetClientRect(gMainWindow, &client);
        UpdatePlaylistScrollLimits(client);
    }
    InvalidatePlaylistControls();
}

void ToggleActivePlaylist() {
    ClampSelectedPlaylist();
    if (gSelectedPlaylistIndex < 0) return;
    if (IsSelectedPlaylistActive()) {
        gRotation.activePlaylistId.clear();
    } else {
        gRotation.activePlaylistId = gPlaylists[static_cast<size_t>(gSelectedPlaylistIndex)].id;
    }
    SaveRotationSettings();
    ResetRotationRuntime();
    InvalidatePlaylistControls();
}

void AddWallpapersToSelectedPlaylist() {
    if (!gMainWindow) return;
    ClampSelectedPlaylist();
    if (gSelectedPlaylistIndex < 0) {
        ShowError(L"Create or select a playlist first.");
        return;
    }
    RefreshLibrary(gLibrary);
    if (gLibrary.empty()) {
        ShowError(L"Your library is empty. Choose a wallpaper first, then add it to a playlist.");
        return;
    }

    const int playlistIndex = gSelectedPlaylistIndex;
    const std::wstring playlistName = gPlaylists[static_cast<size_t>(playlistIndex)].name;
    const std::vector<std::wstring> existing = gPlaylists[static_cast<size_t>(playlistIndex)].items;
    std::vector<std::wstring> added;
    if (!PromptAddWallpapers(gMainWindow, playlistName, gLibrary, existing, added)) return;

    Playlist& playlist = gPlaylists[static_cast<size_t>(playlistIndex)];
    bool changed = false;
    for (const std::wstring& path : added) {
        bool exists = false;
        for (const std::wstring& item : playlist.items) {
            if (_wcsicmp(item.c_str(), path.c_str()) == 0) {
                exists = true;
                break;
            }
        }
        if (!exists) {
            playlist.items.push_back(path);
            changed = true;
        }
    }
    if (changed) {
        SavePlaylistsFile();
        RECT client{};
        GetClientRect(gMainWindow, &client);
        UpdatePlaylistScrollLimits(client);
        InvalidatePlaylistControls();
    }
}

void MoveSelectedPlaylistItem(int index, int delta) {
    ClampSelectedPlaylist();
    if (gSelectedPlaylistIndex < 0) return;
    std::vector<std::wstring>& items = gPlaylists[static_cast<size_t>(gSelectedPlaylistIndex)].items;
    const int target = index + delta;
    if (index < 0 || target < 0 || index >= static_cast<int>(items.size()) ||
        target >= static_cast<int>(items.size())) {
        return;
    }
    std::swap(items[static_cast<size_t>(index)], items[static_cast<size_t>(target)]);
    SavePlaylistsFile();
    InvalidatePlaylistControls();
}

void RemoveSelectedPlaylistItem(int index) {
    ClampSelectedPlaylist();
    if (gSelectedPlaylistIndex < 0) return;
    std::vector<std::wstring>& items = gPlaylists[static_cast<size_t>(gSelectedPlaylistIndex)].items;
    if (index < 0 || index >= static_cast<int>(items.size())) return;
    items.erase(items.begin() + index);
    SavePlaylistsFile();
    if (gMainWindow) {
        RECT client{};
        GetClientRect(gMainWindow, &client);
        UpdatePlaylistScrollLimits(client);
    }
    InvalidatePlaylistControls();
}

void ActivatePlaylistItem(int index) {
    ClampSelectedPlaylist();
    if (gSelectedPlaylistIndex < 0) return;
    const std::vector<std::wstring>& items = gPlaylists[static_cast<size_t>(gSelectedPlaylistIndex)].items;
    if (index < 0 || index >= static_cast<int>(items.size())) return;
    const std::wstring path = items[static_cast<size_t>(index)];
    if (!IsAvailablePlaylistItem(path)) {
        ShowError(L"This wallpaper is missing or no longer available. Remove it from the playlist or restore the file.");
        return;
    }
    ApplyMedia(path);
    InvalidatePlaylistControls();
}

void HandlePlaylistHit(const RECT& client, const PlaylistHit& hit) {
    if (hit.kind == PlaylistHitKind::None) return;
    if (hit.kind == PlaylistHitKind::PlaylistRow) {
        if (hit.playlistIndex >= 0 && hit.playlistIndex < static_cast<int>(gPlaylists.size()) &&
            gSelectedPlaylistIndex != hit.playlistIndex) {
            gSelectedPlaylistIndex = hit.playlistIndex;
            gPlaylistItemsScroll = 0;
            UpdatePlaylistScrollLimits(client);
            InvalidatePlaylistControls();
        }
        return;
    }
    switch (hit.kind) {
    case PlaylistHitKind::ItemRow:
        ActivatePlaylistItem(hit.itemIndex);
        break;
    case PlaylistHitKind::ItemUp:
        MoveSelectedPlaylistItem(hit.itemIndex, -1);
        break;
    case PlaylistHitKind::ItemDown:
        MoveSelectedPlaylistItem(hit.itemIndex, 1);
        break;
    case PlaylistHitKind::ItemRemove:
        RemoveSelectedPlaylistItem(hit.itemIndex);
        break;
    default:
        break;
    }
}

LRESULT CALLBACK MainWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CREATE: {
        gButtonFont = MakeFont(10, FW_SEMIBOLD);
        gTitleFont = MakeFont(18, FW_BOLD);
        gHeadingFont = MakeFont(17, FW_SEMIBOLD);
        gBodyFont = MakeFont(11, FW_NORMAL);
        gSmallFont = MakeFont(9, FW_SEMIBOLD);
        gCardTitleFont = MakeFont(10, FW_SEMIBOLD);
        if (gBrandingLogo) {
            DeleteObject(gBrandingLogo);
            gBrandingLogo = nullptr;
        }
        gBrandingLogo = LoadBitmapFromResourceWIC(
            gInstance, IDR_LOGO_DARK, gBrandingLogoWidth, gBrandingLogoHeight);

        auto makeButton = [&](const wchar_t* text, UINT id) -> HWND {
            HWND control = CreateWindowExW(0, L"BUTTON", text,
                WS_CHILD | WS_TABSTOP | BS_OWNERDRAW,
                0, 0, 10, 10, window,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                GetModuleHandleW(nullptr), nullptr);
            if (control && gButtonFont) {
                SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(gButtonFont), TRUE);
            }
            return control;
        };

        gChooseButton = makeButton(L"Choose wallpaper", kButtonChooseImage);
        gLibraryButton = makeButton(L"Open library", kButtonOpenLibrary);
        gSettingsButton = makeButton(L"Open settings folder", kButtonOpenSettings);
        gFillButton = makeButton(L"Fill (crop)", kButtonFill);
        gFitButton = makeButton(L"Fit (black bars)", kButtonFit);
        gStartupButton = makeButton(L"Launch with Windows: Off", kButtonStartup);
        gLibraryFolderButton = makeButton(L"Open library folder", kButtonOpenLibraryFolder);
        gUpdateCheckButton = makeButton(L"Check for updates", kButtonUpdateCheck);
        gUpdateInstallButton = makeButton(L"Install update", kButtonUpdateInstall);
        gUpdateAutoButton = makeButton(L"Auto-check updates: On", kButtonUpdateAuto);
        gMuteButton = makeButton(L"Audio: On", kButtonMuteAudio);
        gPlaylistNewButton = makeButton(L"New", kButtonPlaylistNew);
        gPlaylistRenameButton = makeButton(L"Rename", kButtonPlaylistRename);
        gPlaylistDeleteButton = makeButton(L"Delete", kButtonPlaylistDelete);
        gPlaylistAddButton = makeButton(L"Add wallpapers", kButtonPlaylistAdd);
        gPlaylistActiveButton = makeButton(L"Use for rotation: Off", kButtonPlaylistActive);
        gRotationEnabledButton = makeButton(L"Rotation: Off", kButtonRotationEnabled);
        gRotationShuffleButton = makeButton(L"Shuffle: Off", kButtonRotationShuffle);
        gScheduleEnabledButton = makeButton(L"Schedule: Off", kButtonScheduleEnabled);
        gRotationNextButton = makeButton(L"Next", kButtonRotationNext);
        gIntervalDownButton = makeButton(L"\u2212", kButtonIntervalDown);
        gIntervalUpButton = makeButton(L"+", kButtonIntervalUp);
        gStartDownButton = makeButton(L"\u2212", kButtonStartDown);
        gStartUpButton = makeButton(L"+", kButtonStartUp);
        gEndDownButton = makeButton(L"\u2212", kButtonEndDown);
        gEndUpButton = makeButton(L"+", kButtonEndUp);
        for (int index = 0; index < 7; ++index) {
            gDayButtons[static_cast<size_t>(index)] =
                makeButton(kDayLabels[index], kButtonDayMon + static_cast<UINT>(index));
        }
        LayoutControls(window);
        return 0;
    }

    case WM_SIZE: {
        LayoutControls(window);
        RECT client{};
        GetClientRect(window, &client);
        if (gCurrentView == View::Library) UpdateLibraryScrollLimit(client);
        if (gCurrentView == View::Playlist) UpdatePlaylistScrollLimits(client);
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    }

    case WM_GETMINMAXINFO: {
        auto* limits = reinterpret_cast<MINMAXINFO*>(lParam);
        limits->ptMinTrackSize.x = 980;
        limits->ptMinTrackSize.y = 700;
        return 0;
    }

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case kButtonChooseImage:
        case kCommandChooseImage:
            ChooseAndApplyMedia();
            return 0;
        case kButtonOpenLibrary:
            SetView(View::Library);
            return 0;
        case kButtonOpenSettings:
        case kCommandOpenSettings:
            OpenSettingsFolder();
            return 0;
        case kButtonOpenLibraryFolder:
            OpenLibraryFolder();
            return 0;
        case kButtonFill:
            SetFitMode(FitMode::Fill);
            return 0;
        case kButtonFit:
            SetFitMode(FitMode::Fit);
            return 0;
        case kButtonMuteAudio:
            gMuted = !gMuted;
            WriteSetting(L"Playback", L"Muted", gMuted ? L"1" : L"0");
            gWallpaper.SetMuted(gMuted);
            if (gMuteButton) InvalidateRect(gMuteButton, nullptr, TRUE);
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        case kButtonStartup: {
            const bool next = !gStartupEnabled;
            if (SetStartupEnabled(next)) {
                gStartupEnabled = next;
                if (gStartupButton) InvalidateRect(gStartupButton, nullptr, TRUE);
            } else {
                ShowError(L"LumenWall could not update the Windows startup setting.");
            }
            return 0;
        }
        case kButtonUpdateCheck:
            if (!gUpdateChecking && !gUpdateInstalling && gControlWindow) {
                gUpdateChecking = true;
                gUpdateSilentCheck = false;
                gUpdateStatusText = L"Checking GitHub Releases...";
                if (gUpdateCheckButton) InvalidateRect(gUpdateCheckButton, nullptr, TRUE);
                InvalidateRect(window, nullptr, FALSE);
                HWND target = gControlWindow;
                std::thread([target]() {
                    auto info = std::make_unique<UpdateInfo>(CheckForUpdates(kAppVersion));
                    if (!PostMessageW(target, kAppUpdateCheckedMessage, 0,
                            reinterpret_cast<LPARAM>(info.get()))) {
                        return;
                    }
                    info.release();
                }).detach();
            }
            return 0;
        case kButtonUpdateInstall:
            if (!gUpdateChecking && !gUpdateInstalling && gUpdateInfo.updateAvailable && gControlWindow) {
                gUpdateInstalling = true;
                gUpdateStatusText = L"Downloading update v" + gUpdateInfo.latestVersion + L"...";
                if (gUpdateInstallButton) InvalidateRect(gUpdateInstallButton, nullptr, TRUE);
                InvalidateRect(window, nullptr, FALSE);
                HWND target = gControlWindow;
                UpdateInfo copy = gUpdateInfo;
                DWORD pid = GetCurrentProcessId();
                std::wstring exePath = GetExecutablePath();
                std::thread([target, copy = std::move(copy), pid, exePath = std::move(exePath)]() {
                    auto res = std::make_unique<UpdateInstallResult>(
                        DownloadAndApplyUpdate(copy, pid, exePath));
                    if (!PostMessageW(target, kAppUpdateInstalledMessage, 0,
                            reinterpret_cast<LPARAM>(res.get()))) {
                        return;
                    }
                    res.release();
                }).detach();
            }
            return 0;
        case kButtonUpdateAuto:
            gAutoUpdateCheck = !gAutoUpdateCheck;
            SaveAutoUpdateSetting(gAutoUpdateCheck);
            if (gUpdateAutoButton) InvalidateRect(gUpdateAutoButton, nullptr, TRUE);
            return 0;
        case kButtonPlaylistNew:
            NewPlaylist();
            return 0;
        case kButtonPlaylistRename:
            RenameSelectedPlaylist();
            return 0;
        case kButtonPlaylistDelete:
            DeleteSelectedPlaylist();
            return 0;
        case kButtonPlaylistAdd:
            AddWallpapersToSelectedPlaylist();
            return 0;
        case kButtonPlaylistActive:
            ToggleActivePlaylist();
            return 0;
        case kButtonRotationEnabled:
            gRotation.enabled = !gRotation.enabled;
            SaveRotationSettings();
            ResetRotationRuntime();
            InvalidatePlaylistControls();
            return 0;
        case kButtonRotationShuffle:
            gRotation.shuffle = !gRotation.shuffle;
            SaveRotationSettings();
            InvalidatePlaylistControls();
            return 0;
        case kButtonScheduleEnabled:
            gRotation.scheduleEnabled = !gRotation.scheduleEnabled;
            SaveRotationSettings();
            ResetRotationRuntime();
            InvalidatePlaylistControls();
            return 0;
        case kButtonRotationNext: {
            const bool rotated = RotateToNextWallpaper(false);
            if (rotated && gRotation.enabled) {
                SYSTEMTIME now{};
                GetLocalTime(&now);
                const bool inWindow = !gRotation.scheduleEnabled ||
                    IsWithinSchedule(gRotation, MinuteOfDayFromSystemTime(now), now.wDayOfWeek);
                if (inWindow) {
                    gScheduleWasActive = true;
                    gNextRotationAt = GetTickCount64() + RotationIntervalMs();
                }
            }
            InvalidatePlaylistControls();
            return 0;
        }
        case kButtonIntervalDown:
        case kButtonIntervalUp: {
            const int direction = LOWORD(wParam) == kButtonIntervalUp ? 1 : -1;
            const int stepped = StepRotationInterval(gRotation.intervalMinutes, direction);
            if (stepped != gRotation.intervalMinutes) {
                gRotation.intervalMinutes = stepped;
                SaveRotationSettings();
                ResetRotationRuntime();
                InvalidatePlaylistControls();
            }
            return 0;
        }
        case kButtonStartDown:
        case kButtonStartUp:
            gRotation.scheduleStartMinutes = AdjustMinutesOfDay(gRotation.scheduleStartMinutes,
                LOWORD(wParam) == kButtonStartUp ? 30 : -30);
            SaveRotationSettings();
            ResetRotationRuntime();
            InvalidatePlaylistControls();
            return 0;
        case kButtonEndDown:
        case kButtonEndUp:
            gRotation.scheduleEndMinutes = AdjustMinutesOfDay(gRotation.scheduleEndMinutes,
                LOWORD(wParam) == kButtonEndUp ? 30 : -30);
            SaveRotationSettings();
            ResetRotationRuntime();
            InvalidatePlaylistControls();
            return 0;
        default: {
            const UINT id = LOWORD(wParam);
            if (id >= kButtonDayMon && id <= kButtonDaySun) {
                const unsigned bit = 1u << (id - kButtonDayMon);
                gRotation.scheduleDaysMask ^= bit;
                gRotation.scheduleDaysMask &= 0x7Fu;
                SaveRotationSettings();
                ResetRotationRuntime();
                InvalidatePlaylistControls();
                return 0;
            }
            break;
        }
        }
        break;

    case WM_MOUSEMOVE: {
        if (gCurrentView != View::Library && gCurrentView != View::Playlist) return 0;
        RECT client{};
        GetClientRect(window, &client);
        const POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };

        if (gCurrentView == View::Library) {
            if (!gTrackingLibraryMouse) {
                TRACKMOUSEEVENT track{};
                track.cbSize = sizeof(track);
                track.dwFlags = TME_LEAVE;
                track.hwndTrack = window;
                if (TrackMouseEvent(&track)) {
                    gTrackingLibraryMouse = true;
                }
            }
            const LibraryHit next = HitLibraryItem(client, point);
            if (next != gHoveredLibraryHit) {
                const LibraryHit previous = gHoveredLibraryHit;
                gHoveredLibraryHit = next;
                const LibraryLayout layout = GetLibraryLayout(client);
                auto invalidateTile = [&](int index) {
                    if (index < 0 || index >= static_cast<int>(gLibrary.size())) return;
                    RECT tile = GetLibraryTileRect(layout, static_cast<size_t>(index));
                    RECT clipped{};
                    RECT viewRect{ layout.left, layout.top, layout.right, layout.bottom };
                    if (IntersectRect(&clipped, &tile, &viewRect)) {
                        InvalidateRect(window, &clipped, FALSE);
                    }
                };
                invalidateTile(previous.index);
                if (next.index != previous.index) invalidateTile(next.index);
            }
            return 0;
        }

        if (!gTrackingPlaylistMouse) {
            TRACKMOUSEEVENT track{};
            track.cbSize = sizeof(track);
            track.dwFlags = TME_LEAVE;
            track.hwndTrack = window;
            if (TrackMouseEvent(&track)) {
                gTrackingPlaylistMouse = true;
            }
        }
        const PlaylistHit next = HitPlaylistView(client, point);
        if (next != gHoveredPlaylistHit) {
            gHoveredPlaylistHit = next;
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;
    }

    case WM_MOUSELEAVE: {
        gTrackingLibraryMouse = false;
        gTrackingPlaylistMouse = false;
        if (gHoveredLibraryHit.index >= 0) {
            RECT client{};
            GetClientRect(window, &client);
            const LibraryLayout layout = GetLibraryLayout(client);
            if (gHoveredLibraryHit.index < static_cast<int>(gLibrary.size())) {
                RECT tile = GetLibraryTileRect(layout, static_cast<size_t>(gHoveredLibraryHit.index));
                RECT clipped{};
                RECT viewRect{ layout.left, layout.top, layout.right, layout.bottom };
                if (IntersectRect(&clipped, &tile, &viewRect)) {
                    InvalidateRect(window, &clipped, FALSE);
                }
            }
            gHoveredLibraryHit = {};
        }
        if (gHoveredPlaylistHit.kind != PlaylistHitKind::None) {
            gHoveredPlaylistHit = {};
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        const POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        const int nav = HitSidebarNav(point);
        if (nav >= 0) {
            SetView(static_cast<View>(nav));
            return 0;
        }
        if (gCurrentView == View::Library) {
            RECT client{};
            GetClientRect(window, &client);
            const LibraryHit hit = HitLibraryItem(client, point);
            if (hit.index >= 0 && hit.index < static_cast<int>(gLibrary.size())) {
                if (hit.kind == LibraryHitKind::Delete) {
                    DeleteLibraryWallpaper(static_cast<size_t>(hit.index));
                } else if (hit.kind == LibraryHitKind::Rename) {
                    RenameLibraryWallpaper(static_cast<size_t>(hit.index));
                } else if (hit.kind == LibraryHitKind::Tile) {
                    ApplyMedia(gLibrary[static_cast<size_t>(hit.index)].path);
                }
            }
        } else if (gCurrentView == View::Playlist) {
            RECT client{};
            GetClientRect(window, &client);
            const PlaylistHit hit = HitPlaylistView(client, point);
            HandlePlaylistHit(client, hit);
        }
        return 0;
    }

    case WM_MOUSEWHEEL: {
        RECT client{};
        GetClientRect(window, &client);
        const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        const int steps = delta == 0 ? 0 : (delta > 0 ? 1 : -1);
        if (gCurrentView == View::Library) {
            UpdateLibraryScrollLimit(client);
            gLibraryScroll -= steps * 72;
            UpdateLibraryScrollLimit(client);
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        }
        if (gCurrentView == View::Playlist) {
            POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ScreenToClient(window, &point);
            UpdatePlaylistScrollLimits(client);
            const PlaylistLayout layout = GetPlaylistLayout(client);
            const RECT listRect = GetPlaylistListRect(layout);
            const RECT itemsRect = GetPlaylistItemsListRect(layout);
            if (PtInRect(&listRect, point)) {
                gPlaylistListScroll -= steps * 72;
                UpdatePlaylistScrollLimits(client);
                InvalidateRect(window, nullptr, FALSE);
            } else if (PtInRect(&itemsRect, point)) {
                gPlaylistItemsScroll -= steps * 72;
                UpdatePlaylistScrollLimits(client);
                InvalidateRect(window, nullptr, FALSE);
            }
            return 0;
        }
        return 0;
    }

    case WM_DRAWITEM:
        DrawOwnerButton(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
        return TRUE;

    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        if (gCurrentView == View::Library) UpdateLibraryScrollLimit(client);
        if (gCurrentView == View::Playlist) {
            ClampSelectedPlaylist();
            UpdatePlaylistScrollLimits(client);
        }
        DrawMainWindow(dc, client);
        EndPaint(window, &paint);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_CLOSE:
        ShowWindow(window, SW_HIDE);
        return 0;

    case WM_DESTROY:
        gChooseButton = nullptr;
        gLibraryButton = nullptr;
        gSettingsButton = nullptr;
        gFillButton = nullptr;
        gFitButton = nullptr;
        gStartupButton = nullptr;
        gLibraryFolderButton = nullptr;
        gUpdateCheckButton = nullptr;
        gUpdateInstallButton = nullptr;
        gUpdateAutoButton = nullptr;
        gMuteButton = nullptr;
        gPlaylistNewButton = nullptr;
        gPlaylistRenameButton = nullptr;
        gPlaylistDeleteButton = nullptr;
        gPlaylistAddButton = nullptr;
        gPlaylistActiveButton = nullptr;
        gRotationEnabledButton = nullptr;
        gRotationShuffleButton = nullptr;
        gScheduleEnabledButton = nullptr;
        gRotationNextButton = nullptr;
        gIntervalDownButton = nullptr;
        gIntervalUpButton = nullptr;
        gStartDownButton = nullptr;
        gStartUpButton = nullptr;
        gEndDownButton = nullptr;
        gEndUpButton = nullptr;
        gDayButtons.fill(nullptr);
        if (gButtonFont) DeleteObject(gButtonFont);
        if (gTitleFont) DeleteObject(gTitleFont);
        if (gHeadingFont) DeleteObject(gHeadingFont);
        if (gBodyFont) DeleteObject(gBodyFont);
        if (gSmallFont) DeleteObject(gSmallFont);
        if (gCardTitleFont) DeleteObject(gCardTitleFont);
        gButtonFont = nullptr;
        gTitleFont = gHeadingFont = gBodyFont = gSmallFont = gCardTitleFont = nullptr;
        if (gPreviewBitmap) DeleteObject(gPreviewBitmap);
        gPreviewBitmap = nullptr;
        if (gBrandingLogo) DeleteObject(gBrandingLogo);
        gBrandingLogo = nullptr;
        gBrandingLogoWidth = gBrandingLogoHeight = 0;
        ClearLibraryThumbnails(gLibrary);
        gHoveredLibraryHit = {};
        gHoveredPlaylistHit = {};
        gTrackingLibraryMouse = false;
        gTrackingPlaylistMouse = false;
        gMainWindow = nullptr;
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

HWND CreateMainWindow(HINSTANCE instance) {
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = MainWindowProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hIcon = gAppLargeIcon ? gAppLargeIcon : LoadIconW(nullptr, IDI_APPLICATION);
    windowClass.hIconSm = gAppSmallIcon ? gAppSmallIcon : windowClass.hIcon;
    windowClass.lpszClassName = kMainWindowClass;

    if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return nullptr;
    }

    RECT bounds{ 0, 0, 1120, 780 };
    AdjustWindowRect(&bounds, WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX, FALSE);
    HWND window = CreateWindowExW(
        WS_EX_APPWINDOW,
        kMainWindowClass,
        L"LumenWall",
        WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT,
        bounds.right - bounds.left,
        bounds.bottom - bounds.top,
        nullptr, nullptr, instance, nullptr);
    if (window) {
        ApplyDarkWindowFrame(window);
    }
    return window;
}

LRESULT CALLBACK ControlWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (gTaskbarCreatedMessage != 0 && message == gTaskbarCreatedMessage) {
        AddTrayIcon(window);
        return 0;
    }

    switch (message) {
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case kCommandOpen:
            ShowMainWindow();
            return 0;
        case kCommandChooseImage:
            ShowMainWindow();
            ChooseAndApplyMedia();
            return 0;
        case kCommandOpenLibrary:
            ShowMainWindow();
            SetView(View::Library);
            return 0;
        case kCommandOpenSettings:
            OpenSettingsFolder();
            return 0;
        case kCommandCheckUpdates:
            ShowMainWindow();
            SetView(View::Settings);
            if (gMainWindow) {
                PostMessageW(gMainWindow, WM_COMMAND, kButtonUpdateCheck, 0);
            }
            return 0;
        case kCommandExit:
            DestroyWindow(window);
            return 0;
        default:
            break;
        }
        break;

    case kAppUpdateCheckedMessage: {
        std::unique_ptr<UpdateInfo> info(reinterpret_cast<UpdateInfo*>(lParam));
        gUpdateChecking = false;
        const bool silent = gUpdateSilentCheck;
        gUpdateSilentCheck = false;
        if (info) {
            gUpdateInfo = *info;
            if (!silent || info->updateAvailable) {
                gUpdateStatusText = info->statusMessage;
            } else {
                gUpdateStatusText = std::wstring(L"Up to date (v") + kAppVersion + L").";
            }
            if (info->updateAvailable && silent) {
                ShowMainWindow();
                SetView(View::Settings);
            }
        }
        if (gMainWindow && IsWindow(gMainWindow)) {
            LayoutControls(gMainWindow);
            if (gUpdateCheckButton) InvalidateRect(gUpdateCheckButton, nullptr, TRUE);
            if (gUpdateInstallButton) InvalidateRect(gUpdateInstallButton, nullptr, TRUE);
            InvalidateRect(gMainWindow, nullptr, FALSE);
        }
        return 0;
    }

    case kAppUpdateInstalledMessage: {
        std::unique_ptr<UpdateInstallResult> res(reinterpret_cast<UpdateInstallResult*>(lParam));
        gUpdateInstalling = false;
        if (res) {
            gUpdateStatusText = res->message;
            if (res->success && res->restartPending) {
                DestroyWindow(window);
                return 0;
            }
            if (!res->success) {
                ShowError(res->message);
            }
        }
        if (gMainWindow && IsWindow(gMainWindow)) {
            LayoutControls(gMainWindow);
            if (gUpdateInstallButton) InvalidateRect(gUpdateInstallButton, nullptr, TRUE);
            InvalidateRect(gMainWindow, nullptr, FALSE);
        }
        return 0;
    }

    case WM_TIMER:
        if (wParam == kStartupUpdateTimer) {
            KillTimer(window, kStartupUpdateTimer);
            if (gAutoUpdateCheck && !gUpdateChecking && !gUpdateInstalling) {
                gUpdateChecking = true;
                gUpdateSilentCheck = true;
                HWND target = window;
                std::thread([target]() {
                    auto info = std::make_unique<UpdateInfo>(CheckForUpdates(kAppVersion));
                    if (!PostMessageW(target, kAppUpdateCheckedMessage, 0,
                            reinterpret_cast<LPARAM>(info.get()))) {
                        return;
                    }
                    info.release();
                }).detach();
            }
            return 0;
        }
        if (wParam == kWatchdogTimer) {
            if (!gWallpaper.IsAttached()) {
                const ULONGLONG now = GetTickCount64();
                if (now - gLastAttachAttempt >= 1500) {
                    gLastAttachAttempt = now;
                    std::wstring ignored;
                    if (TryAttachWallpaper(&ignored)) {
                        if (gPaused) {
                            gPaused = false;
                            gWallpaper.SetPaused(false);
                        }
                        if (gMainWindow) InvalidateRect(gMainWindow, nullptr, FALSE);
                    }
                }
                if (gPaused) {
                    gPaused = false;
                    if (gMainWindow) InvalidateRect(gMainWindow, nullptr, FALSE);
                }
            } else {
                const bool shouldPause = gWallpaper.IsVideo() && IsForegroundFullscreenApp();
                if (shouldPause != gPaused) {
                    gPaused = shouldPause;
                    gWallpaper.SetPaused(shouldPause);
                    if (gMainWindow) InvalidateRect(gMainWindow, nullptr, FALSE);
                }
            }
            TickRotation();
        }
        return 0;

    case WM_DISPLAYCHANGE:
        gWallpaper.SyncBounds();
        if (gMainWindow) InvalidateRect(gMainWindow, nullptr, FALSE);
        return 0;

    case kTrayMessage:
        if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
            ShowTrayMenu(window);
            return 0;
        }
        if (lParam == WM_LBUTTONDBLCLK) {
            ShowMainWindow();
            return 0;
        }
        break;

    case WM_DESTROY:
        KillTimer(window, kWatchdogTimer);
        KillTimer(window, kStartupUpdateTimer);
        RemoveTrayIcon();
        if (gMainWindow && IsWindow(gMainWindow)) DestroyWindow(gMainWindow);
        gWallpaper.Destroy();
        ClearLibraryThumbnails(gLibrary);
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

HWND CreateControlWindow(HINSTANCE instance) {
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = ControlWindowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = kControlWindowClass;
    windowClass.hIcon = gAppLargeIcon ? gAppLargeIcon : LoadIconW(nullptr, IDI_APPLICATION);
    windowClass.hIconSm = gAppSmallIcon ? gAppSmallIcon : windowClass.hIcon;

    if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return nullptr;
    }

    return CreateWindowExW(WS_EX_TOOLWINDOW,
        kControlWindowClass, L"LumenWall control", WS_POPUP,
        0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
}

std::wstring GetCommandLineWallpaper() {
    int argumentCount = 0;
    LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
    if (!arguments) return L"";

    std::wstring result;
    if (argumentCount > 1) result = arguments[1];
    LocalFree(arguments);
    return result;
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    gInstance = instance;
    HANDLE instanceMutex = CreateMutexW(nullptr, FALSE, kSingleInstanceMutexName);

    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE) {
        MessageBoxW(nullptr, L"Could not initialize COM.", L"LumenWall", MB_OK | MB_ICONERROR);
        return 1;
    }

    const bool mediaFoundationStarted = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_FULL));
    const bool highResolutionTimer = timeBeginPeriod(1) == TIMERR_NOERROR;

    gSettingsFile = GetSettingsFilePath();
    gPlaylistsFile = GetPlaylistsFilePath();
    gFitMode = ReadFitModeSetting();
    gStartupEnabled = IsStartupEnabled();
    gAutoUpdateCheck = ReadAutoUpdateSetting();
    gMuted = ParseBoolText(ReadSetting(L"Playback", L"Muted"), false);
    gUpdateStatusText = gAutoUpdateCheck
        ? L"Auto-check on startup is enabled."
        : L"Check GitHub Releases for newer versions.";
    LoadRotationSettings();
    LoadPlaylists(gPlaylistsFile, gPlaylists);
    ClampSelectedPlaylist();
    const int initialActiveIndex = FindActivePlaylistIndex();
    gSelectedPlaylistIndex = initialActiveIndex >= 0 ? initialActiveIndex : (gPlaylists.empty() ? -1 : 0);
    {
        std::random_device randomDevice;
        gRotationRng.seed(randomDevice() ^ static_cast<unsigned>(GetTickCount64()) ^
            (static_cast<unsigned>(GetCurrentProcessId()) << 16));
    }
    ResetRotationRuntime();
    gTaskbarCreatedMessage = RegisterWindowMessageW(L"TaskbarCreated");

    gAppLargeIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_LUMENWALL),
        IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    gAppSmallIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_LUMENWALL),
        IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
        LR_DEFAULTCOLOR | LR_DEFAULTSIZE));

    gControlWindow = CreateControlWindow(instance);
    if (!gControlWindow) {
        MessageBoxW(nullptr, L"Could not create the LumenWall control window.", L"LumenWall", MB_OK | MB_ICONERROR);
        DestroyAppIcons();
        if (highResolutionTimer) timeEndPeriod(1);
        if (mediaFoundationStarted) MFShutdown();
        if (SUCCEEDED(comResult)) CoUninitialize();
        return 1;
    }

    gMainWindow = CreateMainWindow(instance);
    if (!gMainWindow) {
        ShowError(L"Could not create the LumenWall control panel window.");
        DestroyWindow(gControlWindow);
        DestroyAppIcons();
        if (highResolutionTimer) timeEndPeriod(1);
        if (mediaFoundationStarted) MFShutdown();
        if (SUCCEEDED(comResult)) CoUninitialize();
        return 1;
    }

    RefreshLibrary(gLibrary);

    gLastAttachAttempt = GetTickCount64();
    std::wstring attachError;
    if (!TryAttachWallpaper(&attachError) && !attachError.empty()) {
        if (attachError.rfind(L"Waiting", 0) != 0) {
            ShowError(attachError);
        }
    }

    AddTrayIcon(gControlWindow);
    SetTimer(gControlWindow, kWatchdogTimer, kWatchdogIntervalMs, nullptr);
    if (gAutoUpdateCheck) {
        SetTimer(gControlWindow, kStartupUpdateTimer, 3500, nullptr);
    }

    std::wstring requestedPath = GetCommandLineWallpaper();
    if (requestedPath.empty()) requestedPath = ReadSetting(L"Wallpaper", L"LastImage");
    if (!requestedPath.empty() && GetFileAttributesW(requestedPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        ApplyMedia(requestedPath);
    }

    ShowMainWindow();

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    if (IsWindow(gControlWindow)) DestroyWindow(gControlWindow);
    DestroyAppIcons();
    if (instanceMutex) CloseHandle(instanceMutex);
    if (highResolutionTimer) timeEndPeriod(1);
    if (mediaFoundationStarted) MFShutdown();
    if (SUCCEEDED(comResult)) CoUninitialize();
    return static_cast<int>(message.wParam);
}
