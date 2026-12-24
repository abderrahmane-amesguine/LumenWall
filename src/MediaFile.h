#pragma once

#include <cwctype>
#include <string>

inline std::wstring LowerFileExtension(const std::wstring& path) {
    const size_t dot = path.find_last_of(L'.');
    const size_t slash = path.find_last_of(L"\\/");
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) {
        return L"";
    }
    std::wstring extension = path.substr(dot);
    for (wchar_t& ch : extension) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return extension;
}

inline bool IsVideoFilePath(const std::wstring& path) {
    const std::wstring extension = LowerFileExtension(path);
    return extension == L".mp4" || extension == L".m4v" || extension == L".mov" ||
        extension == L".wmv" || extension == L".avi" || extension == L".mkv" ||
        extension == L".webm" || extension == L".mpg" || extension == L".mpeg";
}

inline bool IsImageFilePath(const std::wstring& path) {
    const std::wstring extension = LowerFileExtension(path);
    return extension == L".png" || extension == L".jpg" || extension == L".jpeg" ||
        extension == L".bmp" || extension == L".gif" || extension == L".tif" ||
        extension == L".tiff" || extension == L".webp";
}

inline bool IsSupportedMediaPath(const std::wstring& path) {
    return IsImageFilePath(path) || IsVideoFilePath(path);
}
