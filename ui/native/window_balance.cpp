#include "window_balance.h"
#include "com_ptr.h"
#include "session_balance.h"
#include "audio_monitor.h"

#include <audioclient.h>
#include <audiopolicy.h>
#include <dwmapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace WindowBalance {
namespace {

using SessionBalance::Stereo;

enum class ApplyResult { Failed, Unchanged, Changed };

struct Session {
    ComString id;
    DWORD process;
    ComPtr<IChannelAudioVolume> volume;
    HWND window = nullptr;
    DWORD parentProcess = 0;
    bool seen = true;
    bool active = true;
    bool moved = false;
    int pan = 0;
    SessionBalance::Levels levels{};

    ApplyResult ApplyPan(int targetPan, int balance = 0, bool verify = false) {
        const auto gains = SessionBalance::Gains(balance, targetPan);
        if (!verify && !levels.NeedsRead(gains)) {
            pan = targetPan;
            return ApplyResult::Unchanged;
        }
        levels.needsCheck = true;
        Stereo current{};
        const auto channels = static_cast<UINT32>(current.size());
        if (FAILED(volume->GetAllVolumes(channels, current.data()))) return ApplyResult::Failed;
        bool changed = false;
        if (!levels.Apply(current, gains, [&](const Stereo& next) {
            changed = SUCCEEDED(volume->SetAllVolumes(channels, next.data(), &AudioMonitor::SessionChange));
            return changed;
        })) return ApplyResult::Failed;
        pan = targetPan;
        return changed ? ApplyResult::Changed : ApplyResult::Unchanged;
    }
};

// The tray thread owns this state. Out-of-context WinEvent hooks run on that same thread.
HWND g_owner = nullptr;
MoveNotice g_showMoveNotice = nullptr;
HWINEVENTHOOK g_moveHook = nullptr;
HWINEVENTHOOK g_dragHook = nullptr;
HWINEVENTHOOK g_lifetimeHook = nullptr;
bool g_rematch = false;
bool g_movePending = false;
int g_panStrength = 0;
int g_balance = 0;
struct Drag {
    HWND window = nullptr;
    bool finished = false;
    std::optional<int> appliedPan{};
    bool matchPending = false;
};
Drag g_drag;
ComString g_deviceId(nullptr, CoTaskMemFree);
ComPtr<IAudioSessionManager2> g_manager;
std::vector<Session> g_sessions;

struct DisplaySpan {
    double left = 0;
    double center = 0;
    double right = 0;
    HMONITOR primary = nullptr;

    int PanAt(double x, int strength) const {
        const double radius = x < center ? center - left : right - center;
        if (radius <= 0) return 0;
        const double fraction = std::clamp((x - center) / radius, -1.0, 1.0);
        return static_cast<int>(std::lround(strength * fraction));
    }
};

DisplaySpan g_span;

double CenterX(const RECT& bounds) {
    return (bounds.left + static_cast<double>(bounds.right)) * 0.5;
}

BOOL CALLBACK CollectDisplays(HMONITOR, HDC, LPRECT bounds, LPARAM data) {
    auto& span = *reinterpret_cast<DisplaySpan*>(data);
    const double center = CenterX(*bounds);
    span.left = (std::min)(span.left, center);
    span.right = (std::max)(span.right, center);
    return TRUE;
}

HMONITOR PrimaryMonitor() {
    // The primary monitor contains the virtual desktop origin.
    return MonitorFromPoint(POINT{}, MONITOR_DEFAULTTOPRIMARY);
}

DisplaySpan ReadDisplaySpan() {
    DisplaySpan span;
    const auto previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HMONITOR primary = PrimaryMonitor();
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (primary && GetMonitorInfoW(primary, &monitor)) {
        const RECT& bounds = monitor.rcMonitor;
        const double center = CenterX(bounds);
        span = {center, center, center, primary};
        EnumDisplayMonitors(nullptr, nullptr, CollectDisplays, reinterpret_cast<LPARAM>(&span));
        // Use other monitor centers as endpoints. On a side with no monitor, use the primary edge.
        if (span.left == center) span.left = bounds.left;
        if (span.right == center) span.right = bounds.right;
    }
    if (previous) SetThreadDpiAwarenessContext(previous);
    return span;
}

bool CanUseWindow(HWND window) {
    if (!window || !IsWindowVisible(window) || IsIconic(window)
        || (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)
        || GetWindow(window, GW_OWNER)) return false;
    DWORD cloaked = 0;
    return FAILED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || !cloaked;
}

DWORD WindowProcess(HWND window) {
    if (!window) return 0;
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    wchar_t windowClass[32]{};
    if (GetClassNameW(window, windowClass, ARRAYSIZE(windowClass))
        && lstrcmpW(windowClass, L"ApplicationFrameWindow") == 0) {
        // The shell owns the visible frame, but the app owns the CoreWindow inside it.
        HWND content = FindWindowExW(window, nullptr, L"Windows.UI.Core.CoreWindow", nullptr);
        DWORD contentProcess = 0;
        if (content && GetWindowThreadProcessId(content, &contentProcess) && contentProcess)
            return contentProcess;
    }
    return process;
}

struct ProcessParent {
    DWORD process;
    DWORD parent;
};

std::vector<ProcessParent> ReadProcessParents() {
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return {};
    const std::unique_ptr<void, decltype(&CloseHandle)> closeSnapshot(snapshot, CloseHandle);
    std::vector<ProcessParent> parents;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL found = Process32FirstW(snapshot, &entry); found; found = Process32NextW(snapshot, &entry))
        parents.push_back({entry.th32ProcessID, entry.th32ParentProcessID});
    return parents;
}

std::wstring ProcessImage(DWORD pid, FILETIME& started) {
    const std::unique_ptr<void, decltype(&CloseHandle)> process(
        OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid), CloseHandle);
    if (!process) return {};
    FILETIME exit{}, kernel{}, user{};
    if (!GetProcessTimes(process.get(), &started, &exit, &kernel, &user)) return {};
    std::wstring image(32768, L'\0');
    DWORD length = static_cast<DWORD>(image.size());
    if (!QueryFullProcessImageNameW(process.get(), 0, image.data(), &length)) return {};
    image.resize(length);
    return image;
}

DWORD SameExecutableParent(DWORD process, const std::vector<ProcessParent>& parents) {
    const auto entry = std::find_if(parents.begin(), parents.end(), [process](const ProcessParent& candidate) {
        return candidate.process == process;
    });
    if (entry == parents.end() || !entry->parent || entry->parent == process) return 0;

    FILETIME started{}, parentStarted{};
    const auto image = ProcessImage(process, started);
    const auto parentImage = ProcessImage(entry->parent, parentStarted);
    // A reused parent PID could refer to a process that started after its supposed child.
    return !image.empty() && lstrcmpiW(image.c_str(), parentImage.c_str()) == 0
        && CompareFileTime(&parentStarted, &started) <= 0 ? entry->parent : 0;
}

struct WindowSearch {
    size_t missing;
    bool useParent = false;
};

BOOL CALLBACK MatchWindow(HWND window, LPARAM data) {
    const DWORD process = WindowProcess(window);
    auto& search = *reinterpret_cast<WindowSearch*>(data);
    if (!process) return TRUE;
    for (auto& session : g_sessions) {
        if (session.window || process != (search.useParent ? session.parentProcess : session.process)) continue;
        if (!CanUseWindow(window)) break;
        session.window = window;
        --search.missing;
    }
    return search.missing != 0;
}

void FindWindows(HWND preferred, WindowSearch& search) {
    if (!search.missing) return;
    const LPARAM data = reinterpret_cast<LPARAM>(&search);
    if (preferred && !MatchWindow(preferred, data)) return;
    const HWND foreground = GetForegroundWindow();
    if (foreground && foreground != preferred && !MatchWindow(foreground, data)) return;
    EnumWindows(MatchWindow, data);
}

void FollowDraggedWindow() {
    if (!std::exchange(g_drag.matchPending, false)) return;
    const HWND window = g_drag.window;
    const DWORD process = WindowProcess(window);
    if (!process || !CanUseWindow(window)) return;
    // A browser can share one audio helper across multiple top-level windows.
    // Only an explicit drag can take over a valid match, never a focus change.
    for (auto& session : g_sessions) {
        if (session.window == window || !session.active) continue;
        if (process != session.process && process != session.parentProcess) continue;
        session.window = window;
        session.moved = true;
    }
}

void TrackWindows(HWND preferred) {
    // Keep a valid match through focus changes and minimization. One session can serve several windows.
    WindowSearch search{};
    for (auto& session : g_sessions) {
        const DWORD process = WindowProcess(session.window);
        if (process && (process == session.process || process == session.parentProcess)) continue;
        session.window = nullptr;
        session.parentProcess = 0;
        session.moved = false;
        ++search.missing;
    }
    FindWindows(preferred, search);
    if (!search.missing) return;

    // Browser audio helpers can share the window process's executable but have no window of their own.
    const auto parents = ReadProcessParents();
    WindowSearch parentSearch{0, true};
    for (auto& session : g_sessions) {
        if (session.window) continue;
        session.parentProcess = SameExecutableParent(session.process, parents);
        if (session.parentProcess) ++parentSearch.missing;
    }
    FindWindows(preferred, parentSearch);
}

bool ReadWindowBounds(HWND window, RECT& bounds) {
    if (!IsWindowVisible(window) || IsIconic(window)) return false;
    if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds)))) {
        const auto previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const bool found = GetWindowRect(window, &bounds);
        if (previous) SetThreadDpiAwarenessContext(previous);
        if (!found) return false;
    }
    return bounds.right > bounds.left;
}

int PanForWindow(const Session& session) {
    if (!session.window) return 0;
    RECT bounds{};
    if (!ReadWindowBounds(session.window, bounds)) {
        // A minimized window still belongs to this session. Keep its last visible pan.
        return session.pan;
    }
    return g_span.PanAt(CenterX(bounds), g_panStrength);
}

void ClearSessions() {
    for (auto& session : g_sessions) session.ApplyPan(0);
    g_sessions.clear();
    g_drag.appliedPan.reset();
    g_manager.reset();
    g_deviceId.reset();
}

bool TrackSession(IAudioSessionControl& control) {
    AudioSessionState state;
    if (FAILED(control.GetState(&state))) return false;
    if (state == AudioSessionStateExpired) return true;
    IAudioSessionControl2* details = nullptr;
    if (FAILED(control.QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&details)))) return false;
    const ComPtr<IAudioSessionControl2> sessionControl(details);
    LPWSTR instanceId = nullptr;
    if (FAILED(details->GetSessionInstanceIdentifier(&instanceId))) return false;
    ComString id(instanceId, CoTaskMemFree);
    // Preserve the window and original levels when an existing session pauses.
    for (auto& session : g_sessions) {
        if (lstrcmpW(session.id.get(), id.get()) == 0) {
            session.seen = true;
            if (!session.active && state == AudioSessionStateActive) session.levels.Resume();
            if (session.levels.needsCheck) {
                IChannelAudioVolume* fresh = nullptr;
                if (FAILED(control.QueryInterface(IID_PPV_ARGS(&fresh)))) return false;
                session.volume.reset(fresh);
            }
            session.active = state == AudioSessionStateActive;
            return true;
        }
    }
    if (state != AudioSessionStateActive) return true;

    DWORD process = 0;
    // A shared session still supplies the PID of its creator.
    if (details->IsSystemSoundsSession() != S_FALSE || FAILED(details->GetProcessId(&process))
        || !process || process == GetCurrentProcessId()) return true;

    IChannelAudioVolume* volume = nullptr;
    if (FAILED(control.QueryInterface(__uuidof(IChannelAudioVolume), reinterpret_cast<void**>(&volume)))) return true;
    ComPtr<IChannelAudioVolume> channels(volume);
    UINT32 count = 0;
    if (FAILED(channels->GetChannelCount(&count))) return false;
    if (count == 2)
        g_sessions.push_back({std::move(id), process, std::move(channels)});
    return true;
}

enum class ScanResult { Failed, Partial, Complete };

ScanResult ScanSessions() {
    IAudioSessionEnumerator* enumerator = nullptr;
    HRESULT result = g_manager->GetSessionEnumerator(&enumerator);
    const ComPtr<IAudioSessionEnumerator> sessions(enumerator);
    int count = 0;
    if (SUCCEEDED(result)) result = sessions->GetCount(&count);
    if (result == AUDCLNT_E_DEVICE_INVALIDATED) Reopen();
    if (FAILED(result)) return ScanResult::Failed;

    for (auto& session : g_sessions) session.seen = false;
    bool complete = true;
    for (int index = 0; index < count; ++index) {
        IAudioSessionControl* control = nullptr;
        if (FAILED(sessions->GetSession(index, &control))) {
            complete = false;
            continue;
        }
        const ComPtr<IAudioSessionControl> session(control);
        if (!TrackSession(*session)) complete = false;
    }
    // A transient failure to read an entry doesn't mean a session has ended.
    if (!complete) return ScanResult::Partial;
    const auto ended = std::remove_if(g_sessions.begin(), g_sessions.end(), [](Session& session) {
        if (session.seen) return false;
        session.ApplyPan(0);
        return true;
    });
    g_sessions.erase(ended, g_sessions.end());
    return ScanResult::Complete;
}

void QueuePositionUpdate() {
    // Batch location events and do audio work outside the WinEvent callback.
    constexpr UINT intervalMs = 40;
    if (!g_movePending) g_movePending = SetTimer(g_owner, MoveTimer, intervalMs, nullptr) != 0;
}

// A session can start before its top-level window exists, or outlive it.
// Ignore unrelated processes and defer matching until the event burst ends.
void CALLBACK WindowLifetime(HWINEVENTHOOK, DWORD event, HWND window, LONG object, LONG child, DWORD, DWORD) {
    if (!g_owner || !window || object != OBJID_WINDOW || child != CHILDID_SELF || g_rematch) return;
    DWORD process = 0;
    for (const auto& session : g_sessions) {
        if (event == EVENT_OBJECT_DESTROY) {
            if (session.window != window) continue;
        } else {
            if (session.window || !session.active) continue;
            if (!process) process = WindowProcess(window);
            if (!process || (session.process != process && session.parentProcess != process)) continue;
            if (!CanUseWindow(window)) return;
        }
        g_rematch = true;
        QueuePositionUpdate();
        return;
    }
}

void CALLBACK WindowMoved(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG child, DWORD, DWORD) {
    if (!g_owner || !window || object != OBJID_WINDOW || child != CHILDID_SELF) return;
    bool needsUpdate = false;
    for (auto& session : g_sessions) {
        if (!session.active || session.window != window) continue;
        session.moved = true;
        needsUpdate = true;
    }
    if (needsUpdate) QueuePositionUpdate();
}

void CALLBACK DragChanged(HWINEVENTHOOK, DWORD event, HWND window, LONG, LONG, DWORD, DWORD) {
    if (!g_owner || !window) return;
    if (event == EVENT_SYSTEM_MOVESIZESTART || g_drag.window != window) g_drag = {window};
    g_drag.matchPending = true;
    g_drag.finished = event == EVENT_SYSTEM_MOVESIZEEND;
    QueuePositionUpdate();
}

bool UpdatePositions(bool all) {
    bool ok = true;
    if (g_movePending) {
        KillTimer(g_owner, MoveTimer);
        g_movePending = false;
    }
    FollowDraggedWindow();
    const HWND movedWindow = g_drag.finished ? g_drag.window : nullptr;
    for (auto& session : g_sessions) {
        if (!all && !session.moved && !(movedWindow && movedWindow == session.window)) continue;
        session.moved = false;
        if (!session.active && !all) continue;
        const int pan = g_owner ? PanForWindow(session) : 0;
        const auto result = session.ApplyPan(pan, g_balance);
        if (result == ApplyResult::Failed && session.active) ok = false;
        if (result == ApplyResult::Changed && session.window && session.window == g_drag.window)
            g_drag.appliedPan = pan;
    }
    if (g_drag.finished) {
        // A previous update during the drag may have applied the final value already.
        const Drag completed = std::exchange(g_drag, Drag{});
        if (!completed.appliedPan || !g_showMoveNotice) return ok;
        wchar_t title[256]{};
        GetWindowTextW(completed.window, title, ARRAYSIZE(title));
        g_showMoveNotice(g_owner, title, *completed.appliedPan);
    }
    return ok;
}

}

bool Start(HWND owner, int panStrength, MoveNotice showMoveNotice) {
    if (g_owner) return true;
    g_moveHook = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr,
                                WindowMoved, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (!g_moveHook) return false;
    g_dragHook = SetWinEventHook(EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MOVESIZEEND, nullptr,
                                DragChanged, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (!g_dragHook) {
        UnhookWinEvent(g_moveHook);
        return false;
    }
    g_lifetimeHook = SetWinEventHook(EVENT_OBJECT_DESTROY, EVENT_OBJECT_SHOW, nullptr,
                                    WindowLifetime, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (!g_lifetimeHook) {
        UnhookWinEvent(g_dragHook);
        UnhookWinEvent(g_moveHook);
        return false;
    }
    g_owner = owner;
    g_panStrength = panStrength;
    g_showMoveNotice = showMoveNotice;
    g_span = ReadDisplaySpan();
    return true;
}

void StopTracking() {
    if (!g_owner) return;
    UnhookWinEvent(g_moveHook);
    UnhookWinEvent(g_dragHook);
    UnhookWinEvent(g_lifetimeHook);
    g_rematch = false;
    KillTimer(g_owner, MoveTimer);
    g_owner = nullptr;
    g_showMoveNotice = nullptr;
    g_movePending = false;
    g_drag = {};
    for (auto& session : g_sessions) session.window = nullptr;
    if (g_balance) UpdatePositions(true);
    else ClearSessions();
}

void Stop() {
    g_balance = 0;
    StopTracking();
    ClearSessions();
    std::vector<Session>().swap(g_sessions);
}

// Keep baselines for sessions that survive sleep or an audio service reconnect.
void Reopen() {
    g_manager.reset();
    for (auto& session : g_sessions) session.levels.Resume();
}

bool Refresh(IMMDevice* device, int balance, bool rescan) {
    g_balance = balance;
    if (device && !g_owner && !balance && !g_sessions.empty() && !UpdatePositions(true)) return false;
    if (!device || (!g_owner && !balance)) {
        ClearSessions();
        return !balance;
    }
    if (g_owner && PrimaryMonitor() != g_span.primary) g_span = ReadDisplaySpan();
    LPWSTR endpointId = nullptr;
    if (FAILED(device->GetId(&endpointId))) {
        ClearSessions();
        return false;
    }
    ComString id(endpointId, CoTaskMemFree);
    if (g_deviceId && lstrcmpW(g_deviceId.get(), id.get()) != 0) ClearSessions();
    if (!g_manager) {
        IAudioSessionManager2* manager = nullptr;
        if (FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(&manager)))) return false;
        g_manager.reset(manager);
        g_deviceId = std::move(id);
        rescan = true;
    }

    const auto scan = rescan ? ScanSessions() : ScanResult::Complete;
    if (scan == ScanResult::Failed) return false;
    if (rescan && g_owner) TrackWindows(g_drag.finished ? g_drag.window : nullptr);
    // Apply healthy sessions before reporting a partial scan for a bounded retry.
    const bool applied = UpdatePositions(true);
    return applied && scan == ScanResult::Complete;
}

// External channel changes need no device or window enumeration.
bool VerifyLevels() {
    bool ok = true;
    for (auto& session : g_sessions) {
        if (!session.active || (!session.pan && !g_balance)) continue;
        if (session.ApplyPan(session.pan, g_balance, true) == ApplyResult::Failed) ok = false;
    }
    return ok;
}

bool UpdatePositions() {
    const bool rematch = std::exchange(g_rematch, false) || g_drag.finished;
    if (rematch) TrackWindows(g_drag.finished ? g_drag.window : nullptr);
    return UpdatePositions(rematch);
}

void DisplayChanged() {
    if (!g_owner) return;
    g_span = ReadDisplaySpan();
    UpdatePositions(true);
}

}
