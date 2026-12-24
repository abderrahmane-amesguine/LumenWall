#pragma once

#include <Windows.h>

#include <string>
#include <vector>

struct Playlist {
    std::wstring id;
    std::wstring name;
    std::vector<std::wstring> items;
};

struct RotationSettings {
    bool enabled = false;
    int intervalMinutes = 30;
    bool shuffle = false;
    bool scheduleEnabled = false;
    int scheduleStartMinutes = 8 * 60;
    int scheduleEndMinutes = 22 * 60;
    unsigned scheduleDaysMask = 0x7F; // bit 0 = Monday ... bit 6 = Sunday
    std::wstring activePlaylistId;
};

bool IsValidPlaylistNameInput(const std::wstring& input, std::wstring& errorMessage);
bool LoadPlaylists(const std::wstring& filePath, std::vector<Playlist>& playlists);
bool SavePlaylists(const std::wstring& filePath, const std::vector<Playlist>& playlists);
std::wstring GeneratePlaylistId();

std::vector<int> RotationIntervalPresets();
int StepRotationInterval(int currentMinutes, int direction);
int ClampRotationInterval(int minutes);
int AdjustMinutesOfDay(int minutes, int delta);
bool IsWithinSchedule(const RotationSettings& settings, int minuteOfDay, int dayOfWeek);
int MinuteOfDayFromSystemTime(const SYSTEMTIME& time);
int DayBitIndexFromDayOfWeek(int dayOfWeek);
std::wstring FormatTimeOfDay(int minutes);
int ParseTimeOfDay(const std::wstring& text, int fallbackMinutes);
std::wstring FormatIntervalLabel(int minutes);
std::wstring FormatDaysLabel(unsigned mask);
