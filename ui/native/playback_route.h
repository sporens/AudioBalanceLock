#pragma once

#include <windows.h>
#include <algorithm>
#include <string>
#include <vector>

struct PlayingOutput {
    std::wstring id;
    std::vector<DWORD> processes;
};

// Ignore notification sounds. With several active outputs, prefer the foreground
// app, then an active default, then the current route so enumeration order is stable.
inline std::wstring ChooseOutput(const std::vector<PlayingOutput>& playing, DWORD foreground,
                                 const std::wstring& defaultId, const std::wstring& current) {
    int best = -1;
    const std::wstring* selected = &defaultId;
    for (const auto& output : playing) {
        if (output.processes.empty()) continue;
        const bool focused = foreground && std::find(output.processes.begin(), output.processes.end(),
                                                     foreground) != output.processes.end();
        const int score = (focused ? 4 : 0) + (output.id == defaultId ? 2 : 0) + (output.id == current ? 1 : 0);
        if (score > best) {
            best = score;
            selected = &output.id;
        }
    }
    return *selected;
}
