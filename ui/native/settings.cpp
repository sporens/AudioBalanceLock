#include "settings.h"

#include <windows.h>
#include <io.h>
#include <cerrno>
#include <cstdio>
#include <cwchar>

namespace {

bool ReadPanStrength(FILE* file, int& strength) {
    wchar_t token[64]{};
    if (fwscanf(file, L" windowPanStrength=%63ls", token) != 1) return false;

    wchar_t* end = nullptr;
    const long value = std::wcstol(token, &end, 10);
    if (end == token || *end != L'\0' || value < 0 || value > 100) return false;
    strength = static_cast<int>(value);
    return true;
}

}

Settings LoadSettings(const std::filesystem::path& path) {
    Settings settings;
    FILE* file = _wfopen(path.c_str(), L"r");
    bool writeDefault = !file && errno == ENOENT;
    if (file) {
        wchar_t deviceId[1024]{};
        float left = 0.0f, right = 0.0f;
        int icons = 1, notifyOnRestore = 1, panWindows = 0, micRing = 0, autoMute = 0;
        int rearBalance = NoRearBalance, fade = 0;
        // Older bal.txt files can end after any of the optional fields on the first line.
        const int fields = fwscanf(file, L"%1023ls %f %f %d %d %d %d %d %d %d", deviceId, &left, &right,
                                   &icons, &notifyOnRestore, &rearBalance, &fade, &panWindows, &micRing, &autoMute);
        const bool validOutput = fields >= 3 && left >= 0.0f && left <= 1.0f && right >= 0.0f && right <= 1.0f;
        if (validOutput) {
            settings.output.deviceId = deviceId;
            settings.output.left = left;
            settings.output.right = right;
            if (fields >= 6 && rearBalance >= -100 && rearBalance <= 100) settings.output.rearBalance = rearBalance;
            if (fields >= 7 && fade >= -100 && fade <= 100) settings.output.fade = fade;
        }
        if (fields >= 4 && icons >= 0 && icons <= 2) settings.tray.icons = static_cast<TrayIcons>(icons);
        if (fields >= 5) settings.tray.notifyOnRestore = notifyOnRestore != 0;
        if (fields >= 8) settings.tray.panWindows = panWindows == 1;
        if (fields >= 9) settings.tray.micRing = micRing == 1;
        if (fields >= 10) settings.tray.autoMute = autoMute == 1;

        // Import the development build with a separate microphone visibility field.
        int showMic = 1;
        if (fields == 10 && fwscanf(file, L" %d", &showMic) == 1 && !showMic)
            settings.tray.icons = TrayIcons::Speaker;

        // Only rewrite a readable legacy file if its original output settings parsed.
        const bool hasPanStrength = ReadPanStrength(file, settings.windowPanStrength);
        int prompts = 1;
        if (fwscanf(file, L" unmutePrompts=%d", &prompts) == 1)
            settings.tray.unmutePrompts = prompts != 0;
        unsigned modifiers = 0, key = 0;
        if (fwscanf(file, L" muteShortcut=%u %u", &modifiers, &key) == 2) {
            settings.tray.muteModifiers = modifiers;
            settings.tray.muteKey = key;
        }
        writeDefault = validOutput && !hasPanStrength;
        fclose(file);
    }
    if (writeDefault) SaveSettings(path, settings);
    return settings;
}

bool SaveSettings(const std::filesystem::path& path, const Settings& settings) {
    if (path.empty()) return false;
    wchar_t temporary[MAX_PATH]{};
    if (!GetTempFileNameW(path.parent_path().c_str(), L"abl", 0, temporary)) return false;

    // Flush a sibling file before replacing bal.txt so failed writes preserve the saved settings.
    FILE* file = _wfopen(temporary, L"w");
    bool saved = false;
    if (file) {
        const auto& output = settings.output;
        const auto& tray = settings.tray;
        saved = fwprintf(file, L"%ls %f %f %d %d %d %d %d %d %d\nwindowPanStrength=%d\nunmutePrompts=%d\nmuteShortcut=%u %u\n",
                         output.deviceId.c_str(), output.left, output.right,
                         static_cast<int>(tray.icons), tray.notifyOnRestore ? 1 : 0, output.rearBalance,
                         output.fade, tray.panWindows ? 1 : 0, tray.micRing ? 1 : 0,
                         tray.autoMute ? 1 : 0, settings.windowPanStrength, tray.unmutePrompts ? 1 : 0,
                         tray.muteModifiers, tray.muteKey) >= 0
            && fflush(file) == 0 && _commit(_fileno(file)) == 0;
        if (fclose(file) != 0) saved = false;
    }
    if (saved && MoveFileExW(temporary, path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temporary);
    return false;
}
