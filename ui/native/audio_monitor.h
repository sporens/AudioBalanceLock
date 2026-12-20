#pragma once
#include <windows.h>
#include <string>

enum class Capture { Unknown, Idle, Active };

namespace AudioMonitor {
// wParam identifies the input binding. lParam packs capture, mute + 1 and lock status.
constexpr LPARAM MicStatus(Capture capture, int mute, bool unconfirmed = false) {
    return static_cast<LPARAM>(capture) | ((mute + 1) << 8) | (unconfirmed ? 0x400 : 0);
}
constexpr Capture StatusCapture(LPARAM status) { return static_cast<Capture>(status & 0xff); }
constexpr int StatusMute(LPARAM status) { return static_cast<int>((status >> 8) & 3) - 1; }
constexpr bool StatusUnconfirmed(LPARAM status) { return (status & 0x400) != 0; }
constexpr UINT MicChangedMessage = WM_APP + 5;
constexpr UINT PlaybackChanged = WM_APP + 6;
constexpr UINT MuteFailed = WM_APP + 7;
constexpr UINT MuteWatchFailed = WM_APP + 8;
constexpr UINT MonitorStopped = WM_APP + 9;
constexpr UINT ChannelsChanged = WM_APP + 13;
inline constexpr GUID SessionChange = {0xf1079574, 0xfcbb, 0x4d1d, {0x9b, 0xa6, 0x34, 0x4b, 0x13, 0x57, 0x2a, 0x1b}};
void AcknowledgeChannels();
bool Start(HWND window);
UINT PendingPrompt();
int PromptProcesses(UINT token, DWORD* ids, int capacity);
void SetMicMute(bool muted, UINT binding);
void AcceptPrompt(UINT token);
void SetAllMicrophones(bool enabled);
void SetAutoMute(bool enabled);
void SetUnmutePrompts(bool enabled);
std::wstring ActiveOutput(DWORD foreground, const std::wstring& current, bool& multiple, std::wstring& fallback);
bool AcknowledgePlayback();
void Reconnect();
void Stop();
}
