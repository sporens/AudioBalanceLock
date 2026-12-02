#include "window_balance.h"

#include <audioclient.h>
#include <audiopolicy.h>
#include <dwmapi.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

namespace WindowBalance {
namespace {

struct ReleaseCom {
    void operator()(IUnknown* object) const { object->Release(); }
};

template<class T> using ComPtr = std::unique_ptr<T, ReleaseCom>;
using ComString = std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)>;
using Stereo = std::array<float, 2>;

constexpr GUID kPanChange = {0xf1079574, 0xfcbb, 0x4d1d, {0x9b, 0xa6, 0x34, 0x4b, 0x13, 0x57, 0x2a, 0x1b}};

struct Session {
    ComString id;
    DWORD process;
    ComPtr<IChannelAudioVolume> volume;
    HWND window = nullptr;
    RECT bounds{};
    bool seen = true;
    bool moved = false;
    int position = 0;
    Stereo original{};
    Stereo applied{};

    bool Pan(int next) {
        if (next == position) return true;
        UINT32 channels = 0;
        Stereo current{};
        if (FAILED(volume->GetChannelCount(&channels)) || channels != current.size()
            || FAILED(volume->GetAllVolumes(channels, current.data()))) return false;

        // Pick up external changes before moving, and avoid reverting them on restore.
        Stereo baseline = current;
        if (position != 0) {
            for (size_t i = 0; i < baseline.size(); ++i) {
                if (std::fabs(current[i] - applied[i]) < 0.0001f) baseline[i] = original[i];
            }
        }
        Stereo levels = baseline;
        if (next != 0) levels[next > 0 ? 0 : 1] *= 1.0f - std::abs(next) / 100.0f;
        if (levels != current && FAILED(volume->SetAllVolumes(channels, levels.data(), &kPanChange))) return false;
        original = baseline;
        applied = levels;
        position = next;
        return true;
    }
};

HWND g_owner = nullptr;
MoveNotice g_showMoveNotice = nullptr;
HWINEVENTHOOK g_moveHook = nullptr;
bool g_movePending = false;
ComString g_deviceId(nullptr, CoTaskMemFree);
ComPtr<IAudioSessionManager2> g_manager;
std::vector<Session> g_sessions;

struct DisplaySpan {
    double left = 0;
    double center = 0;
    double right = 0;
    HMONITOR primary = nullptr;

    int Position(double x) const {
        const double radius = x < center ? center - left : right - center;
        if (radius <= 0) return 0;
        const double fraction = std::clamp((x - center) / radius, -1.0, 1.0);
        // Keep the far speaker audible when a window is all the way to one side.
        return static_cast<int>(std::lround(75.0 * fraction));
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

BOOL CALLBACK MatchWindow(HWND window, LPARAM data) {
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    auto& missing = *reinterpret_cast<size_t*>(data);
    for (auto& session : g_sessions) {
        if (session.window || session.process != process) continue;
        if (!CanUseWindow(window)) break;
        session.window = window;
        --missing;
    }
    return missing != 0;
}

void TrackWindows() {
    size_t missing = 0;
    for (auto& session : g_sessions) {
        DWORD process = 0;
        if (session.window) GetWindowThreadProcessId(session.window, &process);
        if (process == session.process && CanUseWindow(session.window)) continue;
        session.window = nullptr;
        session.bounds = {};
        session.moved = false;
        ++missing;
    }
    if (missing && MatchWindow(GetForegroundWindow(), reinterpret_cast<LPARAM>(&missing)))
        EnumWindows(MatchWindow, reinterpret_cast<LPARAM>(&missing));
}

bool ReadWindowBounds(HWND window, RECT& bounds) {
    if (!window || !IsWindowVisible(window) || IsIconic(window)) return false;
    if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds)))) {
        const auto previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const bool found = GetWindowRect(window, &bounds);
        if (previous) SetThreadDpiAwarenessContext(previous);
        if (!found) return false;
    }
    return bounds.right > bounds.left;
}

void ClearSessions() {
    for (auto& session : g_sessions) session.Pan(0);
    g_sessions.clear();
    g_manager.reset();
    g_deviceId.reset();
}

void TrackSession(IAudioSessionControl& control) {
    AudioSessionState state;
    if (FAILED(control.GetState(&state)) || state != AudioSessionStateActive) return;
    IAudioSessionControl2* details = nullptr;
    if (FAILED(control.QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&details)))) return;
    const ComPtr<IAudioSessionControl2> sessionControl(details);
    DWORD process = 0;
    if (details->IsSystemSoundsSession() != S_FALSE || details->GetProcessId(&process) != S_OK
        || !process || process == GetCurrentProcessId()) return;

    LPWSTR instanceId = nullptr;
    if (FAILED(details->GetSessionInstanceIdentifier(&instanceId))) return;
    ComString id(instanceId, CoTaskMemFree);
    for (auto& session : g_sessions) {
        if (lstrcmpW(session.id.get(), id.get()) == 0) {
            session.seen = true;
            return;
        }
    }

    IChannelAudioVolume* volume = nullptr;
    if (FAILED(control.QueryInterface(__uuidof(IChannelAudioVolume), reinterpret_cast<void**>(&volume)))) return;
    ComPtr<IChannelAudioVolume> channels(volume);
    UINT32 count = 0;
    if (SUCCEEDED(channels->GetChannelCount(&count)) && count == 2)
        g_sessions.push_back({std::move(id), process, std::move(channels)});
}

void CALLBACK WindowMoved(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG child, DWORD, DWORD) {
    if (!g_owner || !window || object != OBJID_WINDOW || child != CHILDID_SELF) return;
    for (auto& session : g_sessions) {
        if (session.window != window) continue;
        session.moved = true;
        if (!g_movePending) g_movePending = SetTimer(g_owner, MoveTimer, 40, nullptr) != 0;
    }
}

void UpdatePositions(bool all) {
    if (!g_owner) return;
    if (g_movePending) {
        KillTimer(g_owner, MoveTimer);
        g_movePending = false;
    }
    HWND movedWindow = nullptr;
    int movedPan = 0;
    bool panSucceeded = true;
    for (auto& session : g_sessions) {
        if (!all && !session.moved) continue;
        RECT bounds{};
        const bool found = ReadWindowBounds(session.window, bounds);
        const int pan = found ? g_span.Position(CenterX(bounds)) : 0;
        const bool moved = session.moved && found && session.bounds.right > session.bounds.left
            && (bounds.left != session.bounds.left || bounds.top != session.bounds.top);
        session.bounds = found ? bounds : RECT{};
        session.moved = false;
        const bool succeeded = session.Pan(pan);
        if (moved && (!movedWindow || (movedWindow == session.window && !succeeded))) {
            movedWindow = session.window;
            movedPan = pan;
            panSucceeded = succeeded;
        }
    }
    if (movedWindow && g_showMoveNotice) {
        wchar_t title[256]{};
        GetWindowTextW(movedWindow, title, ARRAYSIZE(title));
        g_showMoveNotice(g_owner, title, movedPan, panSucceeded);
    }
}

}

bool Start(HWND owner, MoveNotice showMoveNotice) {
    if (g_owner) return true;
    g_moveHook = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr,
                                WindowMoved, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (!g_moveHook) return false;
    g_owner = owner;
    g_showMoveNotice = showMoveNotice;
    g_span = ReadDisplaySpan();
    return true;
}

void Stop() {
    if (!g_owner) return;
    UnhookWinEvent(g_moveHook);
    KillTimer(g_owner, MoveTimer);
    g_owner = nullptr;
    g_showMoveNotice = nullptr;
    g_movePending = false;
    ClearSessions();
    std::vector<Session>().swap(g_sessions);
}

void Refresh(IMMDevice* device) {
    if (!g_owner) return;
    if (PrimaryMonitor() != g_span.primary) g_span = ReadDisplaySpan();
    LPWSTR endpointId = nullptr;
    if (!device || FAILED(device->GetId(&endpointId))) {
        ClearSessions();
        return;
    }
    ComString id(endpointId, CoTaskMemFree);
    if (!g_manager || lstrcmpW(g_deviceId.get(), id.get()) != 0) {
        ClearSessions();
        IAudioSessionManager2* manager = nullptr;
        if (FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(&manager)))) return;
        g_manager.reset(manager);
        g_deviceId = std::move(id);
    }

    IAudioSessionEnumerator* enumerator = nullptr;
    if (FAILED(g_manager->GetSessionEnumerator(&enumerator))) {
        ClearSessions();
        return;
    }
    const ComPtr<IAudioSessionEnumerator> sessions(enumerator);
    int count = 0;
    if (FAILED(sessions->GetCount(&count))) {
        ClearSessions();
        return;
    }

    for (auto& session : g_sessions) session.seen = false;
    for (int index = 0; index < count; ++index) {
        IAudioSessionControl* control = nullptr;
        if (FAILED(sessions->GetSession(index, &control))) continue;
        const ComPtr<IAudioSessionControl> session(control);
        TrackSession(*session);
    }
    const auto ended = std::remove_if(g_sessions.begin(), g_sessions.end(), [](Session& session) {
        if (session.seen) return false;
        session.Pan(0);
        return true;
    });
    g_sessions.erase(ended, g_sessions.end());
    TrackWindows();
    UpdatePositions(true);
}

void UpdatePositions() {
    UpdatePositions(false);
}

void DisplayChanged() {
    if (!g_owner) return;
    g_span = ReadDisplaySpan();
    UpdatePositions(true);
}

}
