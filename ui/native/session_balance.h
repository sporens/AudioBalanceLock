#pragma once

#include <array>
#include <cmath>
#include <string_view>

namespace SessionBalance {
using Stereo = std::array<float, 2>;

// Match the Bluetooth Audio Sink service or the A2DP driver, never a friendly name.
constexpr bool IsA2dp(std::wstring_view id) {
    for (auto prefix : {std::wstring_view(L"BTHENUM\\{0000110B-0000-1000-8000-00805F9B34FB}"),
                        std::wstring_view(L"BTHA2DP\\")}) {
        if (id.size() < prefix.size()) continue;
        size_t i = 0;
        for (; i < prefix.size(); ++i) {
            wchar_t c = id[i];
            if (c >= L'a' && c <= L'z') c -= L'a' - L'A';
            if (c != prefix[i]) break;
        }
        if (i == prefix.size()) return true;
    }
    return false;
}

constexpr Stereo Gains(int balance, int pan) {
    Stereo gains{1, 1};
    for (int position : {balance, pan}) {
        if (position > 0) gains[0] *= (100 - position) / 100.0f;
        if (position < 0) gains[1] *= (100 + position) / 100.0f;
    }
    return gains;
}

// Preserve external per-channel changes and never attenuate our previous write twice.
struct Levels {
    Stereo original{};
    Stereo applied{};
    Stereo gains{1, 1};
    bool needsCheck = false;

    bool NeedsRead(Stereo target) const {
        return needsCheck || target != gains;
    }

    void Resume() {
        if (gains != Stereo{1, 1}) needsCheck = true;
    }

    template<class Write>
    bool Apply(Stereo current, Stereo target, Write write) {
        Stereo baseline = current;
        Stereo next{};
        for (size_t i = 0; i < current.size(); ++i) {
            if (gains[i] != 1 && std::fabs(current[i] - applied[i]) < 0.0001f)
                baseline[i] = original[i];
            next[i] = baseline[i] * target[i];
        }
        const bool changed = next != current;
        if (changed && !write(next)) {
            needsCheck = true;
            return false;
        }
        needsCheck = false;
        original = baseline;
        applied = next;
        gains = target;
        return true;
    }
};
}
