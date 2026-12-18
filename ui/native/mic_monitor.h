#pragma once
#include <windows.h>

enum class Capture { Unknown, Idle, Active };

namespace MicMonitor {
// The message carries Capture in wParam and mute (-1, 0, 1) in lParam.
constexpr UINT Changed = WM_APP + 5;
bool Start(HWND window);
void Reconnect();
void Stop();
}
