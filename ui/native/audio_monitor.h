#pragma once
#include <windows.h>
#include <string>

enum class Capture { Unknown, Idle, Active };

namespace AudioMonitor {
// The message carries Capture in wParam and mute (-1, 0, 1) in lParam.
constexpr UINT MicChangedMessage = WM_APP + 5;
constexpr UINT PlaybackChanged = WM_APP + 6;
bool Start(HWND window, const std::wstring& output, bool panWindows);
void SetAutoMute(bool enabled);
void SelectOutput(const std::wstring& output, bool panWindows);
void AcknowledgePlayback();
void Reconnect();
void Stop();
}
