#pragma once

#include <algorithm>
#include <cmath>
#include <string>

inline int BalancePosition(float left, float right) {
    const float peak = (std::max)(left, right);
    return peak > 0.0f ? static_cast<int>(std::lround(100.0f * (right - left) / peak)) : 0;
}

// At zero volume the endpoint has no measurable ratio. Only then use the slider.
inline std::wstring BalanceTip(int sliderPosition, float left, float right, bool muted,
                               const std::wstring& label = L"Balance") {
    const int position = left > 0 || right > 0 ? BalancePosition(left, right) : sliderPosition;
    std::wstring text = label + L" \u00b7 ";
    if (position == 0) text += L"Center";
    else {
        text += position < 0 ? L"Left " : L"Right ";
        text += std::to_wstring(std::abs(position)) + L"%";
    }
    if (muted) text += L" (muted)";
    return text;
}
