#pragma once
#include "../ui/native/session_balance.h"
#include <cassert>

inline void TestSessionBalance() {
    using namespace SessionBalance;
    static_assert(IsA2dp(L"BTHENUM\\{0000110b-0000-1000-8000-00805f9b34fb}_VID&0001"));
    static_assert(IsA2dp(L"btha2dp\\DEV_0123456789AB"));
    static_assert(!IsA2dp(L"BTHHFENUM\\BthHFPAudio"));
    static_assert(!IsA2dp(L"BTHENUM\\{0000111E-0000-1000-8000-00805F9B34FB}"));
    static_assert(!IsA2dp(L"USB\\VID_1234"));
    static_assert(!IsA2dp(L"Bluetooth Headphones"));
    static_assert(Gains(-100, 0)[1] == 0 && Gains(100, 0)[0] == 0);
    static_assert(Gains(50, 50)[0] == 0.25f && Gains(50, 50)[1] == 1);
    static_assert(Gains(50, -25)[0] == 0.5f && Gains(50, -25)[1] == 0.75f);

    Levels state;
    Stereo audio{0.8f, 0.4f};
    int writes = 0;
    auto write = [&](Stereo next) { ++writes; audio = next; return true; };
    assert(state.Apply(audio, Gains(50, 0), write));
    assert((audio == Stereo{0.4f, 0.4f}));
    assert(state.Apply(audio, Gains(50, 0), write) && writes == 1);
    assert(state.Apply(audio, Gains(50, -50), write));
    assert((audio == Stereo{0.4f, 0.2f}));
    assert(state.Apply(audio, Gains(50, 0), write));
    assert((audio == Stereo{0.4f, 0.4f}));
    assert(!state.NeedsRead(Gains(50, 0)));
    // A session can survive sleep with either retained or reset channel levels.
    state.Resume();
    assert(state.NeedsRead(Gains(50, 0)));
    const int before = writes;
    assert(state.Apply(audio, Gains(50, 0), write) && writes == before);
    audio = {0.8f, 0.4f};
    state.Resume();
    assert(state.Apply(audio, Gains(50, 0), write) && writes == before + 1);
    assert((audio == Stereo{0.4f, 0.4f}));
    // A failed write must be retried even when the requested gains stay unchanged.
    audio = {0.8f, 0.4f};
    assert(!state.Apply(audio, Gains(50, 0), [](Stereo) { return false; }));
    assert(state.NeedsRead(Gains(50, 0)));
    assert(state.Apply(audio, Gains(50, 0), write) && !state.NeedsRead(Gains(50, 0)));
    assert((audio == Stereo{0.4f, 0.4f}));
    assert(!state.Apply(audio, Gains(-100, 0), [](Stereo) { return false; }));
    assert(state.Apply(audio, Gains(100, 0), write));
    assert((audio == Stereo{0, 0.4f}));
    audio[1] = 0.7f;
    assert(state.Apply(audio, Gains(0, 0), write));
    assert((audio == Stereo{0.8f, 0.7f}));
    assert(state.Apply(audio, Gains(-50, 0), write));
    audio[1] = 0.2f;
    assert(state.Apply(audio, Gains(-50, 0), write));
    assert((audio == Stereo{0.8f, 0.1f}));
    assert(state.Apply(audio, Gains(0, 0), write));
    assert((audio == Stereo{0.8f, 0.2f}));
}
