#pragma once

#include <filesystem>
#include <string>
#include <map>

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

enum class OutputMode { Automatic, WindowsDefault, Fixed };

struct ChannelDetection {
    bool linked = false;
    std::wstring capabilities;

    // Older profiles have no capability snapshot. Adopt the first valid one.
    bool Matches(const std::wstring& current) const {
        return capabilities.empty() || current.empty() || capabilities == current;
    }
};

struct Settings {
    OutputMode mode = OutputMode::Automatic;
    OutputBalance output;
    std::map<std::wstring, OutputBalance> otherOutputs;
    // A preview can establish the channel layout even if its balance is cancelled.
    std::map<std::wstring, ChannelDetection> linkedChannels;

    TrayPreferences tray;
    int windowPanStrength = 75;

    const OutputBalance* Profile(const std::wstring& id) const {
        if (id == output.deviceId) return &output;
        const auto it = otherOutputs.find(id);
        return it == otherOutputs.end() ? nullptr : &it->second;
    }

    // The first line of bal.txt remains the current device for older builds.
    void SwitchOutput(const OutputBalance& initial) {
        if (initial.deviceId == output.deviceId) return;
        if (output.deviceId != L"default") otherOutputs[output.deviceId] = output;
        const auto saved = otherOutputs.find(initial.deviceId);
        output = saved == otherOutputs.end() ? initial : saved->second;
        if (saved != otherOutputs.end()) otherOutputs.erase(saved);
    }
};

Settings LoadSettings(const std::filesystem::path& path);
bool SaveSettings(const std::filesystem::path& path, const Settings& settings);
