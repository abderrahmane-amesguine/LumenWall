#pragma once

#include <Windows.h>

#include <string>

struct SemanticVersion {
    int major = 0;
    int minor = 0;
    int patch = 0;
};

struct UpdateInfo {
    bool checkSucceeded = false;
    bool updateAvailable = false;
    std::wstring currentVersion;
    std::wstring latestVersion;
    std::wstring releaseUrl;
    std::wstring exeUrl;
    std::wstring sha256Url;
    std::wstring setupUrl;
    std::wstring statusMessage;
};

struct UpdateInstallResult {
    bool success = false;
    bool restartPending = false;
    std::wstring message;
};

bool ParseSemanticVersion(const std::wstring& text, SemanticVersion& out);
int CompareSemanticVersion(const SemanticVersion& a, const SemanticVersion& b);
UpdateInfo CheckForUpdates(const std::wstring& currentVersion);
UpdateInstallResult DownloadAndApplyUpdate(
    const UpdateInfo& info,
    DWORD currentPid,
    const std::wstring& currentExePath);
