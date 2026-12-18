#include "../ui/native/settings.h"
#include <cassert>
#include <fstream>
#include <iostream>
#include <windows.h>

int main(int argc, char** argv) {
    assert(argc == 2);
    const auto path = std::filesystem::path(argv[1]) / "bal.txt";
    assert(!std::filesystem::exists(path));
    auto settings = LoadSettings(path);
    assert(settings.tray.icons == TrayIcons::Both && settings.tray.unmutePrompts);
    assert(!settings.tray.autoMute && !settings.tray.muteKey);

    std::ofstream(path) << "default 0.5 1 0\n";
    settings = LoadSettings(path);
    assert(settings.output.left == 0.5f && settings.tray.icons == TrayIcons::Microphone);
    assert(settings.windowPanStrength == 75);

    std::ofstream(path) << "default 1 0.65 2 0 -30 20 1 0 1\n"
                       << "windowPanStrength=101\nunknown=5\nmuteShortcut=3 77\nunmutePrompts=0\n";
    const auto before = std::filesystem::file_size(path);
    settings = LoadSettings(path);
    assert(std::filesystem::file_size(path) == before);
    assert(settings.windowPanStrength == 75 && settings.output.rearBalance == -30);
    assert(settings.tray.muteModifiers == 3 && settings.tray.muteKey == 'M');
    assert(!settings.tray.unmutePrompts && settings.tray.autoMute);
    assert(settings.tray.panWindows && settings.tray.icons == TrayIcons::Speaker);

    settings.windowPanStrength = 40;
    assert(SaveSettings(path, settings));
    settings = LoadSettings(path);
    assert(settings.windowPanStrength == 40 && settings.output.fade == 20);
    assert(!settings.tray.unmutePrompts && settings.tray.muteKey == 'M');

    // A sharing violation must leave the previous file intact.
    HANDLE locked = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    assert(locked != INVALID_HANDLE_VALUE);
    settings.tray.muteKey = 'K';
    assert(!SaveSettings(path, settings));
    CloseHandle(locked);
    assert(LoadSettings(path).tray.muteKey == 'M');
    std::filesystem::remove(path);
    assert(std::filesystem::is_empty(path.parent_path()));
    std::cout << "Settings regression checks passed.\n";
}
