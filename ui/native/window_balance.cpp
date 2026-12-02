#include "window_balance.h"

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
    DWORD parent = 0;
    bool seen = true;
    bool active = true;
    bool moved = false;
    int position = 0;
    Stereo original{};
    Stereo applied{};

    bool ApplyPan(int next) {
        if (next == position) return false;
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
        const bool changed = levels != current;
        if (changed && FAILED(volume->SetAllVolumes(channels, levels.data(), &kPanChange))) return false;
        original = baseline;
        applied = levels;
        position = next;
        return changed;
    }
};

HWND g_owner = nullptr;
MoveNotice g_showMoveNotice = nullptr;
HWINEVENTHOOK g_moveHook = nullptr;
HWINEVENTHOOK g_dragHook = nullptr;
bool g_movePending = false;
int g_panStrength = 0;
struct Drag {
    HWND window = nullptr;
    bool finished = false;
    std::optional<int> appliedPan{};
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

    int Position(double x) const {
        const double radius = x < center ? center - left : right - center;
        if (radius <= 0) return 0;
        const double fraction = std::clamp((x - center) / radius, -1.0, 1.0);
        return static_cast<int>(std::lround(g_panStrength * fraction));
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

using ProcessParents = std::vector<std::pair<DWORD, DWORD>>;

ProcessParents ReadProcessParents() {
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return {};
    const std::unique_ptr<void, decltype(&CloseHandle)> closeSnapshot(snapshot, CloseHandle);
    ProcessParents parents;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL found = Process32FirstW(snapshot, &entry); found; found = Process32NextW(snapshot, &entry))
        parents.emplace_back(entry.th32ProcessID, entry.th32ParentProcessID);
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

DWORD SameExecutableParent(DWORD process, const ProcessParents& parents) {
    const auto entry = std::find_if(parents.begin(), parents.end(), [process](const auto& pair) {
        return pair.first == process;
    });
    if (entry == parents.end() || !entry->second || entry->second == process) return 0;

    FILETIME started{}, parentStarted{};
    const auto image = ProcessImage(process, started);
    const auto parentImage = ProcessImage(entry->second, parentStarted);
    // A reused parent PID could refer to a process that started after its supposed child.
    return !image.empty() && lstrcmpiW(image.c_str(), parentImage.c_str()) == 0
        && CompareFileTime(&parentStarted, &started) <= 0 ? entry->second : 0;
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
        if (session.window || process != (search.useParent ? session.parent : session.process)) continue;
        if (!CanUseWindow(window)) break;
        session.window = window;
        --search.missing;
    }
    return search.missing != 0;
}

void FindWindows(HWND preferred, WindowSearch& search) {
    const LPARAM data = reinterpret_cast<LPARAM>(&search);
    if (search.missing && MatchWindow(preferred, data) && MatchWindow(GetForegroundWindow(), data))
        EnumWindows(MatchWindow, data);
}

void TrackWindows(HWND preferred) {
    WindowSearch search{};
    for (auto& session : g_sessions) {
        const DWORD process = WindowProcess(session.window);
        if (process && (process == session.process || process == session.parent)) continue;
        session.window = nullptr;
        session.moved = false;
        ++search.missing;
    }
    FindWindows(preferred, search);
    if (!search.missing) return;

    const auto parents = ReadProcessParents();
    for (auto& session : g_sessions) {
        if (!session.window) session.parent = SameExecutableParent(session.process, parents);
    }
    search.useParent = true;
    FindWindows(preferred, search);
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
    for (auto& session : g_sessions) session.ApplyPan(0);
    g_sessions.clear();
    g_drag.appliedPan.reset();
    g_manager.reset();
    g_deviceId.reset();
}

void TrackSession(IAudioSessionControl& control) {
    AudioSessionState state;
    if (FAILED(control.GetState(&state)) || state == AudioSessionStateExpired) return;
    IAudioSessionControl2* details = nullptr;
    if (FAILED(control.QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&details)))) return;
    const ComPtr<IAudioSessionControl2> sessionControl(details);
    LPWSTR instanceId = nullptr;
    if (FAILED(details->GetSessionInstanceIdentifier(&instanceId))) return;
    ComString id(instanceId, CoTaskMemFree);
    for (auto& session : g_sessions) {
        if (lstrcmpW(session.id.get(), id.get()) == 0) {
            session.seen = true;
            session.active = state == AudioSessionStateActive;
            return;
        }
    }
    if (state != AudioSessionStateActive) return;

    DWORD process = 0;
    // A shared session still supplies the PID of its creator.
    if (details->IsSystemSoundsSession() != S_FALSE || FAILED(details->GetProcessId(&process))
        || !process || process == GetCurrentProcessId()) return;

    IChannelAudioVolume* volume = nullptr;
    if (FAILED(control.QueryInterface(__uuidof(IChannelAudioVolume), reinterpret_cast<void**>(&volume)))) return;
    ComPtr<IChannelAudioVolume> channels(volume);
    UINT32 count = 0;
    if (SUCCEEDED(channels->GetChannelCount(&count)) && count == 2)
        g_sessions.push_back({std::move(id), process, std::move(channels)});
}

void ScanSessions() {
    IAudioSessionEnumerator* enumerator = nullptr;
    HRESULT result = g_manager->GetSessionEnumerator(&enumerator);
    const ComPtr<IAudioSessionEnumerator> sessions(enumerator);
    int count = 0;
    if (SUCCEEDED(result)) result = sessions->GetCount(&count);
    if (result == AUDCLNT_E_DEVICE_INVALIDATED) ClearSessions();
    if (FAILED(result)) return;

    for (auto& session : g_sessions) session.seen = false;
    for (int index = 0; index < count; ++index) {
        IAudioSessionControl* control = nullptr;
        if (FAILED(sessions->GetSession(index, &control))) continue;
        const ComPtr<IAudioSessionControl> session(control);
        TrackSession(*session);
    }
    const auto ended = std::remove_if(g_sessions.begin(), g_sessions.end(), [](Session& session) {
        if (session.seen) return false;
        session.ApplyPan(0);
        return true;
    });
    g_sessions.erase(ended, g_sessions.end());
}

void QueuePositionUpdate() {
    if (!g_movePending) g_movePending = SetTimer(g_owner, MoveTimer, 40, nullptr) != 0;
}

void CALLBACK WindowMoved(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG child, DWORD, DWORD) {
    if (!g_owner || !window || object != OBJID_WINDOW || child != CHILDID_SELF) return;
    for (auto& session : g_sessions) {
        if (session.window != window) continue;
        session.moved = true;
        QueuePositionUpdate();
    }
}

void CALLBACK DragChanged(HWINEVENTHOOK, DWORD event, HWND window, LONG, LONG, DWORD, DWORD) {
    if (!g_owner || !window) return;
    if (event == EVENT_SYSTEM_MOVESIZESTART || g_drag.window != window) g_drag = {window};
    if (event == EVENT_SYSTEM_MOVESIZEEND) {
        g_drag.finished = true;
        QueuePositionUpdate();
    }
}

void UpdatePositions(bool all) {
    if (!g_owner) return;
    if (g_movePending) {
        KillTimer(g_owner, MoveTimer);
        g_movePending = false;
    }
    const HWND movedWindow = g_drag.finished ? g_drag.window : nullptr;
    for (auto& session : g_sessions) {
        if (!all && !session.moved && !(movedWindow && movedWindow == session.window)) continue;
        session.moved = false;
        if (!session.active) continue;
        RECT bounds{};
        const bool found = ReadWindowBounds(session.window, bounds);
        const int pan = found ? g_span.Position(CenterX(bounds)) : session.window ? session.position : 0;
        const bool changed = session.ApplyPan(pan);
        if (changed && session.window && session.window == g_drag.window) g_drag.appliedPan = pan;
    }
    if (g_drag.finished) {
        const Drag completed = std::exchange(g_drag, Drag{});
        if (!completed.appliedPan || !g_showMoveNotice) return;
        wchar_t title[256]{};
        GetWindowTextW(completed.window, title, ARRAYSIZE(title));
        g_showMoveNotice(g_owner, title, *completed.appliedPan);
    }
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
    g_owner = owner;
    g_panStrength = panStrength;
    g_showMoveNotice = showMoveNotice;
    g_span = ReadDisplaySpan();
    return true;
}

void Stop() {
    if (!g_owner) return;
    UnhookWinEvent(g_moveHook);
    UnhookWinEvent(g_dragHook);
    KillTimer(g_owner, MoveTimer);
    g_owner = nullptr;
    g_showMoveNotice = nullptr;
    g_movePending = false;
    g_drag = {};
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

    ScanSessions();
    TrackWindows(g_drag.finished ? g_drag.window : nullptr);
    UpdatePositions(true);
}

void UpdatePositions() {
    const bool dragFinished = g_drag.finished && g_manager;
    if (dragFinished) {
        ScanSessions();
        TrackWindows(g_drag.window);
    }
    UpdatePositions(dragFinished);
}

void DisplayChanged() {
    if (!g_owner) return;
    g_span = ReadDisplaySpan();
    UpdatePositions(true);
}

}
