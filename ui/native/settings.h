#pragma once

#include <filesystem>
#include <string>

// The slider range is -100 to 100. This sentinel means no rear balance is stored.
constexpr int NoRearBalance = 101;

struct OutputBalance {
    std::wstring deviceId = L"default";
    float left = 1.0f;
    float right = 1.0f;
    int rearBalance = NoRearBalance;
    int fade = 0;
};

struct TrayPreferences {
    bool showIcon = true;
    bool notifyOnRestore = true;
    bool panWindows = false;
    bool micRing = false;
    bool autoMute = false;
    bool showMicIcon = true;
};

struct Settings {
    OutputBalance output;
    TrayPreferences tray;
    int windowPanStrength = 75;
};

Settings LoadSettings(const std::filesystem::path& path);
bool SaveSettings(const std::filesystem::path& path, const Settings& settings);
