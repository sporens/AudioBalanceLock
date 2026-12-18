#pragma once
#include <windows.h>
#include <string>

enum class Capture { Unknown, Idle, Active };

namespace AudioMonitor {
// The message carries Capture in wParam and mute (-1, 0, 1) in lParam.
constexpr UINT MicChangedMessage = WM_APP + 5;
constexpr UINT PlaybackChanged = WM_APP + 6;
constexpr UINT MuteFailed = WM_APP + 7;
constexpr UINT MuteWatchFailed = WM_APP + 8;
bool Start(HWND window, const std::wstring& output, bool panWindows);
UINT PendingPrompt();
int PromptProcesses(UINT token, DWORD* ids, int capacity);
void SetMicMute(bool muted);
void AcceptPrompt(UINT token);
void SetAutoMute(bool enabled);
void SetUnmutePrompts(bool enabled);
void SelectOutput(const std::wstring& output, bool panWindows);
void AcknowledgePlayback();
void Reconnect();
void Stop();
}
