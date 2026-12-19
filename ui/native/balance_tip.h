#pragma once

#include <algorithm>
#include <cmath>
#include <string>

inline int BalancePosition(float left, float right) {
    const float peak = (std::max)(left, right);
    return peak > 0.0f ? static_cast<int>(std::lround(100.0f * (right - left) / peak)) : 0;
}

inline int ChannelPercent(float level) {
    return static_cast<int>(std::lround(std::clamp(level, 0.0f, 1.0f) * 100.0f));
}

// At zero volume the endpoint has no measurable ratio. Only then use the slider.
inline std::wstring BalanceTip(int sliderPosition, float left, float right, bool muted) {
    const int position = left > 0 || right > 0 ? BalancePosition(left, right) : sliderPosition;
    std::wstring text = L"Balance \u00b7 ";
    if (position == 0) text += L"Center";
    else {
        text += position < 0 ? L"Left " : L"Right ";
        text += std::to_wstring(std::abs(position)) + L"%";
    }
    if (muted) text += L" (muted)";
    return text + L"\nLeft " + std::to_wstring(ChannelPercent(left)) +
           L"%    Right " + std::to_wstring(ChannelPercent(right)) + L"%";
}
