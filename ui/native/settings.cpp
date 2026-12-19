#include "settings.h"

#include <windows.h>
#include <io.h>
#include <cerrno>
#include <cstdio>
#include <cwchar>
#include <sstream>

namespace {

// Parse each named option independently so a missing, unknown, or malformed
// line cannot swallow the preferences that follow it.
void ReadOption(const std::wstring& line, Settings& settings) {
    const auto separator = line.find(L'=');
    if (separator == std::wstring::npos) return;
    const auto name = line.substr(0, separator);
    std::wistringstream value(line.substr(separator + 1));
    if (name == L"linkedChannels") {
        std::wstring id, linked, capabilities;
        if (!(value >> id >> linked) || id == L"default" || (linked != L"0" && linked != L"1")) return;
        if (value >> capabilities) {
            wchar_t extra;
            if (capabilities.size() > 160 || capabilities.find_first_not_of(L"0123456789.,-") != std::wstring::npos
                || (value >> extra)) return;
        }
        settings.linkedChannels[id] = {linked == L"1", capabilities};
        return;
    }
    if (name == L"outputProfile") {
        OutputBalance profile;
        wchar_t extra;
        if (value >> profile.deviceId >> profile.left >> profile.right >> profile.rearBalance >> profile.fade &&
            !(value >> extra) && profile.deviceId != L"default" && profile.deviceId != settings.output.deviceId &&
            profile.left >= 0 && profile.left <= 1 && profile.right >= 0 && profile.right <= 1 &&
            profile.rearBalance >= -100 && profile.rearBalance <= NoRearBalance &&
            profile.fade >= -100 && profile.fade <= 100)
            settings.otherOutputs[profile.deviceId] = profile;
        return;
    }
    int first = 0;
    if (!(value >> first)) return;
    int second = 0;
    if (name == L"muteShortcut" && !(value >> second)) return;
    wchar_t extra;
    if (value >> extra) return;
    if (name == L"outputMode" && first >= 0 && first <= 2)
        settings.mode = static_cast<OutputMode>(first);
    else if (name == L"windowPanStrength" && first >= 0 && first <= 100)
        settings.windowPanStrength = first;
    else if (name == L"micPlacementAttempted" && first == 1)
        settings.tray.micPlacementAttempted = true;
    else if (name == L"balancePlacementAttempted" && first == 1)
        settings.tray.balancePlacementAttempted = true;
    // Keep the original key for existing installations.
    else if (name == L"muteOutline" && (first == 0 || first == 1))
        settings.tray.muteGlow = first != 0;
    else if (name == L"allMicrophones" && (first == 0 || first == 1))
        settings.tray.allMicrophones = first != 0;
    else if (name == L"unmutePrompts" && (first == 0 || first == 1))
        settings.tray.unmutePrompts = first != 0;
    else if (name == L"muteShortcut" && first >= 0 && first <= 7 && second >= 0 && second <= 255) {
        settings.tray.muteModifiers = static_cast<unsigned>(first);
        settings.tray.muteKey = static_cast<unsigned>(second);
    }
}

}

Settings LoadSettings(const std::filesystem::path& path) {
    Settings settings;
    FILE* file = _wfopen(path.c_str(), L"r");
    bool writeDefault = !file && errno == ENOENT;
    settings.tray.allMicrophones = writeDefault; // Preserve default-only mode on upgrade.
    if (file) {
        wchar_t line[2048]{};
        if (!fgetws(line, 2048, file)) {
            fclose(file);
            return settings;
        }
        wchar_t deviceId[1024]{};
        float left = 0.0f, right = 0.0f;
        int icons = 1, notifyOnRestore = 1, panWindows = 0, micRing = 0, autoMute = 0;
        int rearBalance = NoRearBalance, fade = 0;
        // Older bal.txt files can end after any of the optional fields on the first line.
        int showMic = 1;
        const int fields = swscanf(line, L"%1023ls %f %f %d %d %d %d %d %d %d %d", deviceId, &left, &right,
                                   &icons, &notifyOnRestore, &rearBalance, &fade, &panWindows, &micRing, &autoMute, &showMic);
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
        if (fields == 11 && !showMic) settings.tray.icons = TrayIcons::Speaker;

        // Migrate first-line-only files. Do not overwrite manually edited options on load.
        bool hasOptions = false;
        while (fgetws(line, 2048, file)) {
            hasOptions = true;
            ReadOption(line, settings);
        }
        writeDefault = validOutput && !hasOptions && !ferror(file);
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
        saved = fwprintf(file, L"%ls %f %f %d %d %d %d %d %d %d\nwindowPanStrength=%d\nunmutePrompts=%d\nmuteShortcut=%u %u\nallMicrophones=%d\nmuteOutline=%d\nmicPlacementAttempted=%d\nbalancePlacementAttempted=%d\n",
                         output.deviceId.c_str(), output.left, output.right,
                         static_cast<int>(tray.icons), tray.notifyOnRestore ? 1 : 0, output.rearBalance,
                         output.fade, tray.panWindows ? 1 : 0, tray.micRing ? 1 : 0,
                         tray.autoMute ? 1 : 0, settings.windowPanStrength, tray.unmutePrompts ? 1 : 0,
                         tray.muteModifiers, tray.muteKey, tray.allMicrophones ? 1 : 0, tray.muteGlow ? 1 : 0,
                         tray.micPlacementAttempted ? 1 : 0, tray.balancePlacementAttempted ? 1 : 0) >= 0
            && fwprintf(file, L"outputMode=%d\n", static_cast<int>(settings.mode)) >= 0;
        for (const auto& [id, profile] : settings.otherOutputs) {
            if (!saved) break;
            saved = fwprintf(file, L"outputProfile=%ls %f %f %d %d\n", id.c_str(), profile.left,
                             profile.right, profile.rearBalance, profile.fade) >= 0;
        }
        for (const auto& [id, detection] : settings.linkedChannels) {
            if (!saved) break;
            saved = fwprintf(file, L"linkedChannels=%ls %d%ls%ls\n", id.c_str(), detection.linked ? 1 : 0,
                             detection.capabilities.empty() ? L"" : L" ", detection.capabilities.c_str()) >= 0;
        }
        saved = saved && fflush(file) == 0 && _commit(_fileno(file)) == 0;
        if (fclose(file) != 0) saved = false;
    }
    if (saved && MoveFileExW(temporary, path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temporary);
    return false;
}
