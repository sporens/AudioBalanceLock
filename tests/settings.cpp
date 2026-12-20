#include "channel_probe.h"
#include "session_balance.h"
#include "../ui/native/settings.h"
#include "../ui/native/playback_route.h"
#include "../ui/native/balance_tip.h"
#include "../ui/native/balance_wheel.h"
#include <cassert>
#include <fstream>
#include <iostream>
#include <windows.h>

#include "../ui/native/microphone_group.h"
#include <vector>

struct TestMic {
    std::wstring deviceId;
    int mute;
    bool fails = false;
    bool ignoresWrite = false;
    bool unreadable = false;
    int writes = 0;
    bool WriteMute(int state) {
        int device = mute;
        return SetVerifiedMute(mute, state, [&](int target) {
            ++writes;
            if (!fails && !ignoresWrite) device = target;
            return !fails;
        }, [&] { return unreadable ? -1 : device; });
    }
};

void CheckMuteRecovery() {
    for (bool all : {false, true}) {
        MicrophoneGroup group;
        TestMic headset{L"headset", 0}, laptop{L"laptop", 1};
        std::vector<TestMic*> inputs{&headset};
        if (all) inputs.push_back(&laptop);
        MuteRecovery retry;
        auto enforce = [&](unsigned now) {
            group.Apply(inputs, false, all, headset.deviceId, 1, false);
            retry.Update(now, true, MicrophoneGroup::MuteState(inputs, false), false);
        };
        // The first request fails, then the driver accepts a write without applying it.
        headset.fails = true;
        enforce(100);
        assert(retry.Timeout(100) == 50 && headset.mute == 0);
        retry.Update(140, true, 0, false);
        assert(retry.Timeout(140) == 10 && retry.Timeout(150) == 0);
        retry.OnTimeout();
        headset.fails = false;
        headset.ignoresWrite = true;
        enforce(150);
        assert(retry.Timeout(150) == 150 && headset.mute == 0);
        retry.OnTimeout();
        headset.ignoresWrite = false;
        enforce(300);
        assert(headset.mute == 1 && headset.writes == 3 && laptop.writes == 0);
        assert(!retry.Pending() && retry.Timeout(300) == INFINITE);
        // Recovery preserves the original live-device snapshot.
        assert(group.Apply(inputs, false, all, headset.deviceId, 0, true));
        assert(headset.mute == 0 && laptop.mute == 1);
    }

    MuteRecovery retry;
    unsigned now = 0;
    for (auto delay : {50u, 150u, 300u, 600u}) {
        retry.Update(now, true, -1, true);
        assert(retry.Timeout(now) == delay);
        now += delay;
        retry.OnTimeout();
    }
    retry.Update(now, true, 0, false);
    assert(!retry.Pending() && retry.Timeout(now) == INFINITE);
    retry.Update(now, true, 1, false);
    retry.Update(now, true, 1, true);
    assert(retry.Pending()); // Missing volume subscription even though mute is confirmed.
    retry.Update(now, false, 0, true);
    assert(!retry.Pending()); // Releasing the lock cancels any pending retry.
}

void CheckMicrophones() {
    MicrophoneGroup group;
    TestMic laptop{L"laptop", 0}, webcam{L"webcam", 1}, headset{L"headset", 0};
    std::vector<TestMic*> devices{&laptop, &webcam};
    auto state = [&] { return MicrophoneGroup::MuteState(devices, false); };
    auto apply = [&](int target, bool release = false) {
        return group.Apply(devices, false, true, laptop.deviceId, target, release);
    };
    // Rebinding, capture changes and reconnecting must never replay an unmute.
    for (bool all : {false, true}) {
        TestMic replacement{L"replacement", 1};
        std::vector<TestMic*> inputs{&replacement};
        for (int observed : {1, 1, -1, 0, 1}) {
            replacement.mute = observed;
            assert(group.Apply(inputs, false, all, replacement.deviceId, 0, false));
            assert(replacement.writes == 0 && replacement.mute == observed);
        }
        assert(group.Apply(inputs, false, all, replacement.deviceId, 0, true));
        assert(replacement.writes == 1 && replacement.mute == 0);
        assert(group.Apply(inputs, false, all, replacement.deviceId, 1, false));
        assert(replacement.writes == 2 && replacement.mute == 1);
        group.Clear();
    }
    assert(state() == 0 && apply(0) && webcam.mute == 1);
    assert(apply(1) && state() == 1);
    devices = {&webcam, &headset};
    assert(apply(1) && headset.mute == 1);
    devices.push_back(&laptop);
    webcam.mute = 0; // Outside unmute must not rewrite the original snapshot.
    assert(apply(1) && state() == 1);
    assert(apply(0, true) && !laptop.mute && !headset.mute && webcam.mute);
    headset.fails = true;
    assert(!apply(1) && state() == 0 && laptop.mute);
    headset.fails = false;
    assert(apply(1) && state() == 1);
    assert(MicrophoneGroup::MuteState(devices, true) == -1);
    headset.mute = -1;
    headset.unreadable = true;
    const int writes = headset.writes;
    assert(!apply(1) && state() == -1 && headset.writes == writes + 1);
    headset.unreadable = false;
    assert(apply(1) && state() == 1);
    // A communications headset can be live even with the default mic muted.
    headset.mute = 0;
    headset.ignoresWrite = true;
    assert(!apply(1) && state() == 0 && laptop.mute && webcam.mute);
    headset.ignoresWrite = false;
    assert(apply(1) && state() == 1);
    headset.ignoresWrite = true;
    assert(!apply(0, true) && headset.mute == 1);
    assert(apply(1) && state() == 1);
    headset.ignoresWrite = false;
    assert(apply(0, true) && !headset.mute && !laptop.mute && webcam.mute);
    laptop.mute = headset.mute = 1;
    assert(apply(1) && apply(0, true) && !laptop.mute && headset.mute && webcam.mute);
}

void CheckPlayback() {
    std::vector<PlayingOutput> active;
    auto choose = [&](DWORD pid) { return ChooseOutput(active, pid, L"speakers", L"headphones"); };
    assert(choose(12) == L"speakers");
    active.push_back({L"headphones", {12, 15}});
    assert(choose(34) == L"headphones");
    active.push_back({L"speakers", {34}});
    assert(choose(15) == L"headphones");
    assert(choose(34) == L"speakers" && choose(0) == L"speakers");
    active[1] = {L"hdmi", {34}};
    assert(choose(0) == L"headphones" && choose(34) == L"hdmi");
    active[0].processes.clear();
    assert(choose(15) == L"hdmi");
    assert(ChooseOutput({}, 0, L"", L"gone").empty());
}

int main(int argc, char** argv) {
    TestSessionBalance();
    TestChannelProbe();
    CheckPlayback();
    CheckMicrophones();
    CheckMuteRecovery();
    BalanceWheel wheel;
    assert(wheel.Steps(30) == 0 && wheel.Steps(60) == 0 && wheel.Steps(30) == 1);
    assert(wheel.Steps(-90) == 0 && wheel.Steps(90) == 0);
    assert(BalanceWheel::Move(0, wheel.Steps(120)) == 5);
    assert(BalanceWheel::Move(5, wheel.Steps(-240)) == -5);
    assert(BalanceWheel::Move(98, 1) == 100 && BalanceWheel::Move(-98, -1) == -100);
    assert(BalanceTip(BalancePosition(.5f, 1.f), .4f, .8f, false) ==
           L"Balance \u00b7 Right 50%");
    assert(BalanceTip(BalancePosition(1.f, 0.f), 1.f, 0.f, true) ==
           L"Balance \u00b7 Left 100% (muted)");
    assert(BalanceTip(BalancePosition(1.f, .75f), 0, 0, false) ==
           L"Balance \u00b7 Left 25%");
    assert(BalanceTip(BalancePosition(.8f, .8f), .8f, .8f, false) ==
           L"Balance \u00b7 Center");
    // Failed or partial writes must not advertise the requested slider position.
    assert(BalanceTip(0, .8f, .4f, false, L"Headphones") == L"Headphones \u00b7 Left 50%");
    assert(BalanceTip(0, .8f, .4f, false) ==
           L"Balance \u00b7 Left 50%");
    assert(BalanceTip(75, .5f, .5f, false) ==
           L"Balance \u00b7 Center");
    assert(argc == 2);
    const auto path = std::filesystem::path(argv[1]) / "bal.txt";
    assert(!std::filesystem::exists(path));
    auto settings = LoadSettings(path);
    assert(settings.tray.icons == TrayIcons::Both && settings.tray.unmutePrompts);
    assert(!settings.tray.muteGlow);
    assert(settings.tray.allMicrophones && LoadSettings(path).tray.allMicrophones);
    assert(!settings.tray.autoMute && !settings.tray.muteKey);

    std::ofstream(path) << "default 0.5 1 0\n";
    settings = LoadSettings(path);
    assert(!settings.tray.allMicrophones && !LoadSettings(path).tray.allMicrophones);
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

    assert(!settings.tray.allMicrophones);
    settings.tray.allMicrophones = true;
    assert(!settings.tray.micPlacementAttempted);
    settings.tray.micPlacementAttempted = true;
    assert(!settings.tray.balancePlacementAttempted);
    settings.tray.balancePlacementAttempted = true;
    settings.tray.muteGlow = true;
    settings.windowPanStrength = 40;
    assert(SaveSettings(path, settings));
    settings = LoadSettings(path);
    assert(settings.tray.micPlacementAttempted && settings.tray.balancePlacementAttempted);
    assert(settings.tray.muteGlow && settings.tray.allMicrophones && settings.windowPanStrength == 40 && settings.output.fade == 20);
    assert(!settings.tray.unmutePrompts && settings.tray.muteKey == 'M');

    // Old files opt into automatic routing. Each physical output owns its own ratio.
    assert(settings.mode == OutputMode::Automatic);
    assert(settings.linkedChannels.empty());
    settings.linkedChannels[L"speakers"] = {false, {}};
    const std::wstring capabilities = L"-60,0,0.5,1,0,2.0";
    settings.linkedChannels[L"headphones"] = {true, capabilities};
    settings.linkedChannels[L"preview-only"] = {true, {}};
    settings.output.deviceId = L"speakers";
    settings.SwitchOutput(OutputBalance{L"headphones", 0.4f, 1.f});
    assert(settings.output.left == 0.4f && settings.output.rearBalance == NoRearBalance);
    settings.mode = OutputMode::Fixed;
    assert(SaveSettings(path, settings));
    settings = LoadSettings(path);
    assert(settings.mode == OutputMode::Fixed && settings.output.deviceId == L"headphones");
    assert(settings.linkedChannels.at(L"headphones").linked && !settings.linkedChannels.at(L"speakers").linked);
    assert(settings.linkedChannels.at(L"preview-only").linked && !settings.Profile(L"preview-only"));
    const auto detected = settings.linkedChannels.at(L"headphones");
    assert(detected.capabilities == capabilities && detected.Matches(capabilities));
    assert(detected.Matches(L"")); // Temporary capability read failure.
    assert(!detected.Matches(L"-60,0,1,1,0,2.0")); // New volume step.
    assert(!detected.Matches(L"-60,0,0.5,1,1,2.0")); // Absolute Volume disabled.
    assert(!detected.Matches(L"-60,0,0.5,1,0,3.0")); // Driver upgrade.
    assert(settings.linkedChannels.at(L"speakers").Matches(capabilities)); // Legacy result.
    settings.SwitchOutput(OutputBalance{L"speakers"});
    assert(settings.output.right == 0.65f && settings.output.rearBalance == -30 && settings.output.fade == 20);
    settings.SwitchOutput(OutputBalance{L"headphones"});
    assert(settings.output.left == 0.4f && settings.otherOutputs.size() == 1);
    settings.mode = OutputMode::WindowsDefault;
    assert(SaveSettings(path, settings) && LoadSettings(path).mode == OutputMode::WindowsDefault);
    std::ofstream(path, std::ios::app) << "outputProfile=bad 2 1 0 0\noutputMode=4\n"
        << "linkedChannels=default 1\nlinkedChannels=bad 2\nlinkedChannels=headphones 0 extra\n";
    settings = LoadSettings(path);
    assert(settings.linkedChannels.size() == 3 && settings.linkedChannels.at(L"headphones").linked);
    assert(!settings.linkedChannels.at(L"speakers").linked);
    assert(settings.otherOutputs.size() == 1 && settings.mode == OutputMode::WindowsDefault);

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
