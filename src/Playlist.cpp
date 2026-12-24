#include "Playlist.h"

#include <Windows.h>

#include <algorithm>
#include <cstdio>
#include <cwctype>

namespace {
std::wstring TrimWhitespace(const std::wstring& value) {
    size_t start = 0;
    while (start < value.size() && (value[start] == L' ' || value[start] == L'\t' ||
        value[start] == L'\r' || value[start] == L'\n')) {
        ++start;
    }
    size_t end = value.size();
    while (end > start && (value[end - 1] == L' ' || value[end - 1] == L'\t' ||
        value[end - 1] == L'\r' || value[end - 1] == L'\n')) {
        --end;
    }
    return value.substr(start, end - start);
}

std::wstring ReadProfileString(const wchar_t* section, const wchar_t* key,
    const std::wstring& filePath) {
    std::vector<wchar_t> buffer(32768, L'\0');
    GetPrivateProfileStringW(section, key, L"", buffer.data(),
        static_cast<DWORD>(buffer.size()), filePath.c_str());
    return std::wstring(buffer.data());
}
} // namespace

bool IsValidPlaylistNameInput(const std::wstring& input, std::wstring& errorMessage) {
    const std::wstring name = TrimWhitespace(input);
    if (name.empty()) {
        errorMessage = L"Enter a name for the playlist.";
        return false;
    }
    if (name.size() > 80) {
        errorMessage = L"Keep the playlist name under 80 characters.";
        return false;
    }
    for (const wchar_t ch : name) {
        if (ch < 32) {
            errorMessage = L"A playlist name cannot contain control characters.";
            return false;
        }
    }
    return true;
}

bool LoadPlaylists(const std::wstring& filePath, std::vector<Playlist>& playlists) {
    playlists.clear();
    if (filePath.empty()) return false;
    if (GetFileAttributesW(filePath.c_str()) == INVALID_FILE_ATTRIBUTES) return true;

    const int count = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Meta", L"Count", 0, filePath.c_str())), 0, 512);
    for (int index = 0; index < count; ++index) {
        const std::wstring section = L"Playlist" + std::to_wstring(index);
        Playlist playlist;
        playlist.id = TrimWhitespace(ReadProfileString(section.c_str(), L"Id", filePath));
        playlist.name = TrimWhitespace(ReadProfileString(section.c_str(), L"Name", filePath));
        if (playlist.id.empty() || playlist.name.empty()) continue;

        const int itemCount = std::clamp(
            static_cast<int>(GetPrivateProfileIntW(section.c_str(), L"Items", 0, filePath.c_str())), 0, 10000);
        playlist.items.reserve(static_cast<size_t>(itemCount));
        for (int itemIndex = 0; itemIndex < itemCount; ++itemIndex) {
            const std::wstring key = L"Item" + std::to_wstring(itemIndex);
            const std::wstring path = TrimWhitespace(ReadProfileString(section.c_str(), key.c_str(), filePath));
            if (!path.empty()) playlist.items.push_back(path);
        }
        playlists.push_back(std::move(playlist));
    }
    return true;
}

bool SavePlaylists(const std::wstring& filePath, const std::vector<Playlist>& playlists) {
    if (filePath.empty()) return false;

    const size_t separator = filePath.find_last_of(L"\\/");
    if (separator != std::wstring::npos) {
        CreateDirectoryW(filePath.substr(0, separator).c_str(), nullptr);
    }

    std::wstring content;
    content.reserve(1024 + playlists.size() * 512);
    content += L"[Meta]\r\n";
    content += L"Count=" + std::to_wstring(playlists.size()) + L"\r\n";
    for (size_t index = 0; index < playlists.size(); ++index) {
        const Playlist& playlist = playlists[index];
        content += L"\r\n[Playlist" + std::to_wstring(index) + L"]\r\n";
        content += L"Id=" + playlist.id + L"\r\n";
        content += L"Name=" + playlist.name + L"\r\n";
        content += L"Items=" + std::to_wstring(playlist.items.size()) + L"\r\n";
        for (size_t itemIndex = 0; itemIndex < playlist.items.size(); ++itemIndex) {
            content += L"Item" + std::to_wstring(itemIndex) + L"=" + playlist.items[itemIndex] + L"\r\n";
        }
    }

    const std::wstring data = std::wstring(1, L'\uFEFF') + content;
    HANDLE file = CreateFileW(filePath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const DWORD bytes = static_cast<DWORD>(data.size() * sizeof(wchar_t));
    const BOOL ok = WriteFile(file, data.data(), bytes, &written, nullptr);
    CloseHandle(file);
    return ok && written == bytes;
}

std::wstring GeneratePlaylistId() {
    static int counter = 0;
    ++counter;
    return L"pl_" + std::to_wstring(GetTickCount64()) + L"_" + std::to_wstring(counter);
}

std::vector<int> RotationIntervalPresets() {
    return { 1, 5, 10, 15, 30, 60, 120, 240, 360, 720, 1440 };
}

int ClampRotationInterval(int minutes) {
    return std::clamp(minutes, 1, 1440);
}

int StepRotationInterval(int currentMinutes, int direction) {
    const std::vector<int> presets = RotationIntervalPresets();
    currentMinutes = ClampRotationInterval(currentMinutes);
    if (direction < 0) {
        int result = presets.front();
        for (const int preset : presets) {
            if (preset < currentMinutes) result = preset;
        }
        return result;
    }
    for (const int preset : presets) {
        if (preset > currentMinutes) return preset;
    }
    return presets.back();
}

int AdjustMinutesOfDay(int minutes, int delta) {
    constexpr int kDay = 24 * 60;
    int value = (minutes + delta) % kDay;
    if (value < 0) value += kDay;
    return value;
}

int DayBitIndexFromDayOfWeek(int dayOfWeek) {
    // SYSTEMTIME.wDayOfWeek: 0 = Sunday ... 6 = Saturday.
    return (dayOfWeek + 6) % 7; // 0 = Monday ... 6 = Sunday
}

bool IsWithinSchedule(const RotationSettings& settings, int minuteOfDay, int dayOfWeek) {
    if (!settings.scheduleEnabled) return true;
    if (settings.scheduleDaysMask == 0) return false;

    minuteOfDay = std::clamp(minuteOfDay, 0, 24 * 60 - 1);
    const int currentBit = DayBitIndexFromDayOfWeek(dayOfWeek);
    const int previousBit = (currentBit + 6) % 7;
    const bool currentDayEnabled = (settings.scheduleDaysMask & (1u << currentBit)) != 0;
    const bool previousDayEnabled = (settings.scheduleDaysMask & (1u << previousBit)) != 0;

    const int start = std::clamp(settings.scheduleStartMinutes, 0, 24 * 60 - 1);
    const int end = std::clamp(settings.scheduleEndMinutes, 0, 24 * 60 - 1);
    if (start == end) {
        return currentDayEnabled;
    }
    if (start < end) {
        return currentDayEnabled && minuteOfDay >= start && minuteOfDay < end;
    }
    // Overnight window, for example 22:00 to 06:00.
    if (minuteOfDay >= start) return currentDayEnabled;
    if (minuteOfDay < end) return previousDayEnabled;
    return false;
}

int MinuteOfDayFromSystemTime(const SYSTEMTIME& time) {
    return static_cast<int>(time.wHour) * 60 + static_cast<int>(time.wMinute);
}

std::wstring FormatTimeOfDay(int minutes) {
    minutes = std::clamp(minutes, 0, 24 * 60 - 1);
    const int hours = minutes / 60;
    const int mins = minutes % 60;
    wchar_t buffer[16]{};
    swprintf_s(buffer, L"%02d:%02d", hours, mins);
    return buffer;
}

int ParseTimeOfDay(const std::wstring& text, int fallbackMinutes) {
    int hours = -1;
    int minutes = -1;
    if (swscanf_s(text.c_str(), L"%d:%d", &hours, &minutes) != 2) {
        return fallbackMinutes;
    }
    if (hours < 0 || hours > 23 || minutes < 0 || minutes > 59) {
        return fallbackMinutes;
    }
    return hours * 60 + minutes;
}

std::wstring FormatIntervalLabel(int minutes) {
    minutes = ClampRotationInterval(minutes);
    if (minutes < 60) {
        return minutes == 1 ? L"1 minute" : std::to_wstring(minutes) + L" minutes";
    }
    if (minutes == 60) return L"1 hour";
    if (minutes % 60 == 0) return std::to_wstring(minutes / 60) + L" hours";
    return std::to_wstring(minutes / 60) + L" h " + std::to_wstring(minutes % 60) + L" min";
}

std::wstring FormatDaysLabel(unsigned mask) {
    mask &= 0x7F;
    if (mask == 0) return L"No days";
    if (mask == 0x7F) return L"Every day";
    if (mask == 0x1F) return L"Weekdays";
    if (mask == 0x60) return L"Weekends";

    static const wchar_t* names[] = { L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat", L"Sun" };
    std::wstring label;
    for (int bit = 0; bit < 7; ++bit) {
        if ((mask & (1u << bit)) == 0) continue;
        if (!label.empty()) label += L", ";
        label += names[bit];
    }
    return label;
}
