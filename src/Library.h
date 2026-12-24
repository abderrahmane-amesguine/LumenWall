#pragma once

#include <Windows.h>

#include <string>
#include <vector>

struct LibraryItem {
    std::wstring path;
    std::wstring name;
    bool isVideo = false;
    HBITMAP thumbnail = nullptr;
};

std::wstring GetLibraryDirectory();
bool IsPathInsideLibrary(const std::wstring& path);
std::wstring ImportIntoLibrary(const std::wstring& sourcePath);
void RefreshLibrary(std::vector<LibraryItem>& items);
void ClearLibraryThumbnails(std::vector<LibraryItem>& items);
HBITMAP CreateShellThumbnail(const std::wstring& path, int width, int height);
