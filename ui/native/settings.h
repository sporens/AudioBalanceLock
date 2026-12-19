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

// Preserve the old speaker visibility field: 0 meant microphone only, 1 meant both.
enum class TrayIcons { Microphone = 0, Both = 1, Speaker = 2 };

struct TrayPreferences {
    TrayIcons icons = TrayIcons::Both;
    bool notifyOnRestore = true;
    bool panWindows = false;
    bool micRing = false;
    bool micPlacementAttempted = false;
    bool balancePlacementAttempted = false;
    bool muteGlow = false;
    bool allMicrophones = false;
    bool autoMute = false;
    bool unmutePrompts = true;
    unsigned muteModifiers = 0;
    unsigned muteKey = 0;
};

struct Settings {
    OutputBalance output;
    TrayPreferences tray;
    int windowPanStrength = 75;
};

Settings LoadSettings(const std::filesystem::path& path);
bool SaveSettings(const std::filesystem::path& path, const Settings& settings);
