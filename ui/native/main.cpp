#include <windows.h>
#include <windowsx.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <devicetopology.h>
#include "session_balance.h"
#include "channel_probe.h"
#include "audio_monitor.h"
#include <shellapi.h>
#include <algorithm>
#include <ksmedia.h>
#include <functiondiscoverykeys_devpkey.h>
#include <cmath>
#include <filesystem>
#include <new>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "../../app-resource.h"
#include "com_ptr.h"
#include "balance_tip.h"
#include "balance_wheel.h"
#include "settings.h"
#include "mute_glow.h"
#include "window_balance.h"

#ifdef _MSC_VER
#pragma comment(lib, "Ole32.lib")
#pragma comment(lib, "Shell32.lib")
#pragma comment(lib, "Advapi32.lib")
#endif

// Settings and audio state are owned by the tray thread.
Settings g_settings;

int g_lockedRearChannel = -1;
struct BalanceMethod {
    bool session = false;
    bool tested = false;

    static BalanceMethod ForOutput(const std::wstring& id, IMMDevice& device, IAudioEndpointVolume& volume);
    void Resolve(const std::wstring& id, IMMDevice& device, IAudioEndpointVolume& volume, float left, float right);
};
BalanceMethod g_method;
IAudioEndpointVolume* g_endpointVolume = nullptr;
IMMDevice* g_currentDevice = nullptr;
ComPtr<IMMDeviceEnumerator> g_deviceEnumerator;
constexpr UINT kPlaceIcons = WM_APP + 11;
constexpr UINT kMicMessage = WM_APP + 4;
constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kRestoreMessage = WM_APP + 2;
constexpr UINT kOpenMenuMessage = WM_APP + 3;
int g_muteHotkeyId = 0;
constexpr wchar_t kTrayWindowClass[] = L"AudioBalanceTray";
constexpr wchar_t kStartupKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kStartupEntry[] = L"AudioBalanceLock";
struct TrayEntry {
    NOTIFYICONDATAW data{};
    bool added = false;
    bool version4 = false;

    void Initialize(HWND owner, UINT id, UINT message) {
        data.cbSize = sizeof(data);
        data.hWnd = owner;
        data.uID = id;
        data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
        data.uCallbackMessage = message;
    }

    bool SetVisible(bool visible, bool changed = false) {
        if (visible == added && !changed) return true;
        if (!visible) {
            if (added && !Shell_NotifyIconW(NIM_DELETE, &data)) return false;
            added = false;
            return true;
        }
        if (!data.hIcon) return false;
        if (added && Shell_NotifyIconW(NIM_MODIFY, &data)) return true;
        added = Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
        if (added) {
            data.uVersion = NOTIFYICON_VERSION_4;
            version4 = Shell_NotifyIconW(NIM_SETVERSION, &data) != FALSE;
        }
        return added;
    }

    bool Bounds(RECT& bounds) const {
        NOTIFYICONIDENTIFIER icon{};
        icon.cbSize = sizeof(icon);
        icon.hWnd = data.hWnd;
        icon.uID = data.uID;
        return added && SUCCEEDED(Shell_NotifyIconGetRect(&icon, &bounds));
    }
};

TrayEntry g_speaker, g_microphone;
bool g_menuFromMic = false;
Capture g_capture = Capture::Unknown;
int g_micState = -1;
bool g_muteUnconfirmed = false;
UINT g_micBinding = 0;
bool g_micDecorated = false;
UINT g_taskbarCreated = 0;

using ShowPopupCallback = void (*)(HWND, LONG, LONG);
using ShowNoticeCallback = void (*)(HWND);
using AppCallback = void (*)();
using WarningCallback = void (*)(const wchar_t*, const wchar_t*, BOOL);
WarningCallback g_showWarning = nullptr;

void Warn(const wchar_t* heading, const wchar_t* message, BOOL urgent = FALSE) {
    g_showWarning(heading, message, urgent);
}

void WarnSave(const wchar_t* heading) {
    Warn(heading, L"Check that you have permission to write to the app folder.");
}

ShowPopupCallback g_showBalancePopup = nullptr;
ShowPopupCallback g_showTrayPopup = nullptr;
ShowNoticeCallback g_showRestoreNotice = nullptr;
WindowBalance::MoveNotice g_showMoveNotice = nullptr;
AppCallback g_micChanged = nullptr;
AppCallback g_placeIcons = nullptr;
AppCallback g_shutdownApp = nullptr;
HINSTANCE g_nativeModule = nullptr;

struct OutputDevice {
    std::wstring id;
    std::wstring name;
    OutputMode mode = OutputMode::Fixed;
};

using PlaybackCallback = void (*)(int steps); // Zero means a route change.
PlaybackCallback g_outputChanged = nullptr;
std::wstring g_activeOutput, g_defaultOutput, g_outputName;
HWINEVENTHOOK g_foregroundHook = nullptr;
constexpr UINT kForegroundChanged = WM_APP + 12;

const std::wstring& Route(OutputMode mode) {
    if (mode == OutputMode::Automatic) return g_activeOutput;
    if (mode == OutputMode::WindowsDefault) return g_defaultOutput;
    return g_settings.output.deviceId;
}

void CALLBACK ForegroundChanged(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
    PostMessageW(g_speaker.data.hWnd, kForegroundChanged, 0, 0);
}

bool UpdateRoute() {
    static DWORD pid = 0;
    const HWND foreground = GetForegroundWindow();
    DWORD current = 0;
    if (foreground && GetWindowThreadProcessId(foreground, &current) && current != GetCurrentProcessId()
        && foreground != FindWindowW(L"Shell_TrayWnd", nullptr)) pid = current;
    bool multiple = false;
    std::wstring fallback;
    auto active = AudioMonitor::ActiveOutput(pid, g_activeOutput, multiple, fallback);
    if (multiple && !g_foregroundHook)
        g_foregroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
            ForegroundChanged, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (!multiple && g_foregroundHook) {
        UnhookWinEvent(g_foregroundHook);
        g_foregroundHook = nullptr;
    }
    if (active == g_activeOutput && fallback == g_defaultOutput) return false;
    g_defaultOutput = std::move(fallback);
    g_activeOutput = std::move(active);
    return true;
}

std::vector<OutputDevice> g_balanceDevices;
constexpr GUID kBalanceChange = {0x64a19e42, 0x4fa6, 0x4e9f, {0xa8, 0x66, 0xd7, 0x91, 0x50, 0xe4, 0x68, 0x20}};

enum class BalanceResult { Unchanged, Changed, Failed };

BalanceResult SetBalanceLevels(IAudioEndpointVolume* volume, float left, float right, UINT first = 0) {
    bool changed = false;
    bool failed = false;
    const float levels[] = {left, right};
    for (UINT channel = 0; channel < 2; ++channel) {
        float current = 0.0f;
        if (FAILED(volume->GetChannelVolumeLevelScalar(first + channel, &current))) {
            failed = true;
        } else if (std::fabs(current - levels[channel]) > 0.001f) {
            if (FAILED(volume->SetChannelVolumeLevelScalar(first + channel, levels[channel], &kBalanceChange)))
                failed = true;
            else
                changed = true;
        }
    }
    if (failed) return BalanceResult::Failed;
    return changed ? BalanceResult::Changed : BalanceResult::Unchanged;
}

void SliderRatio(int value, float& left, float& right) {
    const float position = static_cast<float>(std::clamp(value, -100, 100)) / 100.0f;
    left = position > 0.0f ? 1.0f - position : 1.0f;
    right = position < 0.0f ? 1.0f + position : 1.0f;
}

int FindRearPair(IMMDevice* device, IAudioEndpointVolume* volume) {
    UINT channels = 0;
    if (FAILED(volume->GetChannelCount(&channels)) || channels < 4) return -1;

    IPropertyStore* properties = nullptr;
    if (FAILED(device->OpenPropertyStore(STGM_READ, &properties))) return -1;
    const ComPtr<IPropertyStore> store(properties);
    PROPVARIANT speakers;
    PropVariantInit(&speakers);
    constexpr PROPERTYKEY physicalSpeakers = {
        {0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}}, 3
    };
    const HRESULT result = store->GetValue(physicalSpeakers, &speakers);
    const DWORD mask = SUCCEEDED(result) && speakers.vt == VT_UI4 ? speakers.ulVal : 0;
    PropVariantClear(&speakers);

    constexpr DWORD required = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT
                             | SPEAKER_BACK_LEFT | SPEAKER_BACK_RIGHT;
    if ((mask & required) != required) return -1;

    UINT mapped = 0;
    int rear = 0;
    // The endpoint's channel indices follow the order of set bits in the speaker mask.
    for (DWORD bit = 1; bit; bit <<= 1) {
        if (!(mask & bit)) continue;
        ++mapped;
        if (bit < SPEAKER_BACK_LEFT) ++rear;
    }
    return mapped == channels ? rear : -1;
}

BalanceResult ApplyBalanceRatio(IAudioEndpointVolume* volume, float left, float right,
                                int rearChannel = -1, int rearBalance = NoRearBalance, int fade = 0) {
    float master = 0.0f;
    if (!volume || FAILED(volume->GetMasterVolumeLevelScalar(&master))) return BalanceResult::Failed;

    // Older configurations saved absolute levels. Normalize either format
    // before applying the ratio at the user's current master volume.
    const float peak = (std::max)(left, right);
    const bool adjustRear = rearChannel >= 0 && rearBalance >= -100 && rearBalance <= 100;
    float rearLevel, frontLevel;
    SliderRatio(adjustRear ? fade : 0, frontLevel, rearLevel);
    frontLevel *= master;
    const auto front = SetBalanceLevels(volume, peak > 0 ? frontLevel * left / peak : frontLevel,
                                         peak > 0 ? frontLevel * right / peak : frontLevel);
    if (!adjustRear) return front;

    float rearLeft, rearRight;
    SliderRatio(rearBalance, rearLeft, rearRight);
    const auto rear = SetBalanceLevels(volume, master * rearLevel * rearLeft,
                                        master * rearLevel * rearRight, rearChannel);
    if (front == BalanceResult::Failed || rear == BalanceResult::Failed) return BalanceResult::Failed;
    return front == BalanceResult::Changed || rear == BalanceResult::Changed
        ? BalanceResult::Changed : BalanceResult::Unchanged;
}

BalanceResult ApplySessionBalance(IMMDevice* device, float left, float right) {
    return WindowBalance::Refresh(device, BalancePosition(left, right), false)
        ? BalanceResult::Unchanged : BalanceResult::Failed;
}

BalanceResult RestoreBalance() {
    if (!g_currentDevice || !g_endpointVolume) return BalanceResult::Failed;
    g_method.Resolve(g_settings.output.deviceId, *g_currentDevice, *g_endpointVolume, g_settings.output.left, g_settings.output.right);
    if (g_method.session)
        return ApplySessionBalance(g_currentDevice, g_settings.output.left, g_settings.output.right);
    return ApplyBalanceRatio(g_endpointVolume, g_settings.output.left, g_settings.output.right,
                             g_lockedRearChannel, g_settings.output.rearBalance, g_settings.output.fade);
}

class VolumeCallback final : public IAudioEndpointVolumeCallback {
    LONG refCount = 1;
    LONG pending = 0;
    HWND window;
    UINT_PTR generation;

public:
    VolumeCallback(HWND hwnd, UINT_PTR generation) : window(hwnd), generation(generation) {}

    bool Consume(WPARAM messageGeneration) {
        // A queued notification can outlive its endpoint, so ignore callbacks from older registrations.
        if (messageGeneration != generation) return false;
        InterlockedExchange(&pending, 0);
        return true;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
        if (!object) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IAudioEndpointVolumeCallback)) {
            *object = static_cast<IAudioEndpointVolumeCallback*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return InterlockedIncrement(&refCount);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = InterlockedDecrement(&refCount);
        if (remaining == 0) delete this;
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA notification) override {
        if (!notification) return E_POINTER;
        // Ignore our own writes and coalesce external events onto the tray thread.
        if (notification->guidEventContext != kBalanceChange
            && InterlockedCompareExchange(&pending, 1, 0) == 0
            && !PostMessageW(window, kRestoreMessage, generation, 0)) {
            InterlockedExchange(&pending, 0);
        }
        return S_OK;
    }
};

VolumeCallback* g_callback = nullptr;
UINT_PTR g_callbackGeneration = 0;

IMMDeviceEnumerator* DeviceEnumerator() {
    if (!g_deviceEnumerator) {
        IMMDeviceEnumerator* enumerator = nullptr;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                       __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator)))) {
            g_deviceEnumerator.reset(enumerator);
        }
    }
    return g_deviceEnumerator.get();
}

void CleanupAudio() {
    g_method = {};
    g_lockedRearChannel = -1;
    if (g_callback) {
        g_endpointVolume->UnregisterControlChangeNotify(g_callback);
        g_callback->Release();
        g_callback = nullptr;
    }
    if (g_endpointVolume) {
        g_endpointVolume->Release();
        g_endpointVolume = nullptr;
    }
    if (g_currentDevice) {
        g_currentDevice->Release();
        g_currentDevice = nullptr;
    }
}

bool HasA2dpId(IMMDevice& device) {
    IPropertyStore* raw = nullptr;
    if (FAILED(device.OpenPropertyStore(STGM_READ, &raw))) return false;
    const ComPtr<IPropertyStore> store(raw);
    for (const auto& key : {PKEY_Device_InstanceId, PKEY_Device_Parent, PKEY_Device_HardwareIds}) {
        PROPVARIANT value{};
        bool found = false;
        if (SUCCEEDED(store->GetValue(key, &value))) {
            if (value.vt == VT_LPWSTR && value.pwszVal)
                found = SessionBalance::IsA2dp(value.pwszVal);
            if (value.vt == (VT_VECTOR | VT_LPWSTR)) {
                for (ULONG i = 0; i < value.calpwstr.cElems && !found; ++i) {
                    auto id = value.calpwstr.pElems[i];
                    found = id && SessionBalance::IsA2dp(id);
                }
            }
        }
        PropVariantClear(&value);
        if (found) return true;
    }
    return false;
}

bool IsA2dpOutput(IMMDevice& device) {
    if (HasA2dpId(device)) return true;
    // MMDevice endpoints often expose only an SWD identity. Follow their connector
    // to the actual adapter without parsing opaque endpoint strings.
    IDeviceTopology* raw = nullptr;
    if (FAILED(device.Activate(__uuidof(IDeviceTopology), CLSCTX_ALL, nullptr,
                               reinterpret_cast<void**>(&raw)))) return false;
    const ComPtr<IDeviceTopology> topology(raw);
    IConnector* link = nullptr;
    if (FAILED(topology->GetConnector(0, &link))) return false;
    const ComPtr<IConnector> connector(link);
    LPWSTR id = nullptr;
    if (FAILED(connector->GetDeviceIdConnectedTo(&id)) || !id) return false;
    const ComString adapterId(id, CoTaskMemFree);
    auto* devices = DeviceEnumerator();
    IMMDevice* adapter = nullptr;
    if (!devices || FAILED(devices->GetDevice(id, &adapter))) return false;
    const ComPtr<IMMDevice> connected(adapter);
    return HasA2dpId(*connected);
}

struct ChannelLevels {
    IAudioEndpointVolume& volume;
    bool range(float& minimum, float& maximum, float& step) {
        return SUCCEEDED(volume.GetVolumeRange(&minimum, &maximum, &step));
    }
    bool read(float& left, float& right) {
        return SUCCEEDED(volume.GetChannelVolumeLevel(0, &left))
            && SUCCEEDED(volume.GetChannelVolumeLevel(1, &right));
    }
    bool write(float value) {
        return SUCCEEDED(volume.SetChannelVolumeLevel(0, value, &kBalanceChange));
    }
};

namespace BalanceSave {
constexpr UINT_PTR Timer = 4;
bool dirty = false;
void Flush(HWND owner);

void Schedule(HWND owner) {
    dirty = true;
    if (!SetTimer(owner, Timer, 400, nullptr)) Flush(owner);
}
}

int AbsoluteVolumeDisabled() {
    DWORD disabled = 0, size = sizeof(disabled);
    const auto status = RegGetValueW(HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Control\\Bluetooth\\Audio\\AVRCP\\CT", L"DisableAbsoluteVolume",
        RRF_RT_REG_DWORD, nullptr, &disabled, &size);
    if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND) return 0;
    return status == ERROR_SUCCESS ? (disabled ? 1 : 0) : -1;
}

// Only inspect capabilities at detection and device binding, never while scrolling.
std::wstring OutputCapabilities(IMMDevice& device, IAudioEndpointVolume& volume) {
    float low, high, increment;
    DWORD support = 0;
    if (FAILED(volume.GetVolumeRange(&low, &high, &increment)) || !std::isfinite(low)
        || !std::isfinite(high) || !std::isfinite(increment) || increment <= 0 || low >= high
        || FAILED(volume.QueryHardwareSupport(&support))) return {};
    const int disabled = IsA2dpOutput(device) ? AbsoluteVolumeDisabled() : 0;
    if (disabled < 0) return {};
    std::wstring version;
    IPropertyStore* raw = nullptr;
    if (SUCCEEDED(device.OpenPropertyStore(STGM_READ, &raw))) {
        const ComPtr<IPropertyStore> store(raw);
        PROPVARIANT value{};
        if (SUCCEEDED(store->GetValue(PKEY_Device_DriverVersion, &value)) && value.vt == VT_LPWSTR
            && value.pwszVal) version = value.pwszVal;
        PropVariantClear(&value);
        if (version.size() > 48 || version.find_first_not_of(L"0123456789.") != std::wstring::npos)
            version.clear();
    }
    return std::to_wstring(low) + L"," + std::to_wstring(high) + L"," + std::to_wstring(increment)
        + L"," + std::to_wstring(support) + L"," + std::to_wstring(disabled) + L"," + version;
}

BalanceMethod BalanceMethod::ForOutput(const std::wstring& id, IMMDevice& device, IAudioEndpointVolume& volume) {
    const auto saved = g_settings.linkedChannels.find(id);
    UINT count = 0;
    if (saved == g_settings.linkedChannels.end() || FAILED(volume.GetChannelCount(&count)) || count != 2)
        return {};
    auto& detection = saved->second;
    const auto current = OutputCapabilities(device, volume);
    if (!detection.Matches(current)) {
        g_settings.linkedChannels.erase(saved);
        BalanceSave::Schedule(g_speaker.data.hWnd);
        return {};
    }
    if (detection.capabilities.empty() && !current.empty()) {
        detection.capabilities = current;
        BalanceSave::Schedule(g_speaker.data.hWnd);
    }
    return {detection.linked, true};
}

struct PendingUndo {
    std::wstring id;
    ChannelProbe::Recovery recovery;
    ULONGLONG started = 0;

    void TryRestore(const std::wstring& output, IAudioEndpointVolume& volume) {
        if (!recovery.pending || id != output) return;
        ChannelLevels channels{volume};
        UINT count = 0;
        if (GetTickCount64() - started > 15000) recovery.pending = false;
        else if (SUCCEEDED(volume.GetChannelCount(&count)) && count == 2) recovery.Restore(channels);
    }
};
PendingUndo g_undo;

void BalanceMethod::Resolve(const std::wstring& id, IMMDevice& device, IAudioEndpointVolume& volume,
                            float left, float right) {
    if (tested || !BalancePosition(left, right)) return;
    UINT count = 0;
    if (FAILED(volume.GetChannelCount(&count)) || count != 2) return;
    ChannelLevels channels{volume};
    ChannelProbe::Recovery recovery;
    const auto result = ChannelProbe::Measure(channels, &recovery);
    if (recovery.pending) g_undo = {id, recovery, GetTickCount64()};
    tested = result != ChannelProbe::Result::AtMinimum;
    if (result == ChannelProbe::Result::AtMinimum) return;
    if (result != ChannelProbe::Result::Unknown) {
        // On interruption, leave the new master level alone and avoid more endpoint writes.
        session = result != ChannelProbe::Result::Independent;
        if ((result == ChannelProbe::Result::Linked || result == ChannelProbe::Result::Independent)
            && !id.empty() && id != L"default") {
            g_settings.linkedChannels[id] = {session, OutputCapabilities(device, volume)};
            BalanceSave::Schedule(g_speaker.data.hWnd);
        }
        return;
    }
    // Fall back to adapter identity only when the driver cannot demonstrate a step.
    // Windows exposes an opt-out, not the negotiated AVRCP state of each headset.
    if (AbsoluteVolumeDisabled() != 0) return;
    session = IsA2dpOutput(device);
}

bool CanSetBalance(IAudioEndpointVolume* volume) {
    UINT channels = 0;
    return volume && SUCCEEDED(volume->GetChannelCount(&channels)) && channels >= 2;
}

ComPtr<IMMDevice> FindActiveEndpoint(const std::wstring& deviceId) {
    auto* devices = DeviceEnumerator();
    if (!devices) return {};

    IMMDevice* device = nullptr;
    const HRESULT found = (deviceId.empty() || deviceId == L"default")
        ? devices->GetDefaultAudioEndpoint(eRender, eConsole, &device)
        : devices->GetDevice(deviceId.c_str(), &device);
    if (FAILED(found)) {
        // Missing devices are routine. Reopen the enumerator on the next lookup after other errors.
        if (found != HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) g_deviceEnumerator.reset();
        return {};
    }
    ComPtr<IMMDevice> endpoint(device);
    DWORD state = 0;
    if (FAILED(endpoint->GetState(&state)) || state != DEVICE_STATE_ACTIVE) return {};
    return endpoint;
}

bool SameEndpoint(IMMDevice* first, IMMDevice* second) {
    if (!first || !second) return false;
    LPWSTR firstId = nullptr;
    LPWSTR secondId = nullptr;
    const bool same = SUCCEEDED(first->GetId(&firstId)) && SUCCEEDED(second->GetId(&secondId))
        && lstrcmpW(firstId, secondId) == 0;
    CoTaskMemFree(firstId);
    CoTaskMemFree(secondId);
    return same;
}

ComPtr<IAudioEndpointVolume> OpenEndpointVolume(IMMDevice& device) {
    IAudioEndpointVolume* volume = nullptr;
    if (FAILED(device.Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                               reinterpret_cast<void**>(&volume)))) return {};
    return ComPtr<IAudioEndpointVolume>(volume);
}

VolumeCallback* RegisterVolumeCallback(HWND hwnd, IAudioEndpointVolume* volume) {
    auto* callback = new (std::nothrow) VolumeCallback(hwnd, ++g_callbackGeneration);
    if (!callback || FAILED(volume->RegisterControlChangeNotify(callback))) {
        if (callback) callback->Release();
        return nullptr;
    }
    return callback;
}

void AdoptAudioEndpoint(IMMDevice* device, IAudioEndpointVolume* volume, VolumeCallback* callback) {
    device->AddRef();
    volume->AddRef();
    CleanupAudio();
    g_currentDevice = device;
    g_endpointVolume = volume;
    g_callback = callback;
    g_lockedRearChannel = FindRearPair(device, volume);
}

std::filesystem::path ExecutablePath() {
    std::wstring executable(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, executable.data(),
                                          static_cast<DWORD>(executable.size()));
    if (length == 0 || length >= executable.size()) return {};
    executable.resize(length);
    return executable;
}

std::filesystem::path ConfigPath() {
    const auto executable = ExecutablePath();
    return executable.empty() ? std::filesystem::path{} : executable.parent_path() / L"bal.txt";
}

bool StartsAtSignIn() {
    DWORD size = 0;
    return RegGetValueW(HKEY_CURRENT_USER, kStartupKey, kStartupEntry,
                        RRF_RT_REG_SZ, nullptr, nullptr, &size) == ERROR_SUCCESS;
}

bool SetStartAtSignIn(bool enabled) {
    if (!enabled) {
        const LSTATUS result = RegDeleteKeyValueW(HKEY_CURRENT_USER, kStartupKey, kStartupEntry);
        return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
    }

    const auto executable = ExecutablePath();
    if (executable.empty()) return false;
    const std::wstring command = L"\"" + executable.native() + L"\" --startup";
    return RegSetKeyValueW(HKEY_CURRENT_USER, kStartupKey, kStartupEntry, REG_SZ,
                           command.c_str(), static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)))
        == ERROR_SUCCESS;
}

// Drops the Run entry when the executable it points at no longer exists.
void PruneStaleStartupEntry() {
    wchar_t command[32768]{};
    DWORD size = sizeof(command);
    if (RegGetValueW(HKEY_CURRENT_USER, kStartupKey, kStartupEntry,
                     RRF_RT_REG_SZ, nullptr, command, &size) != ERROR_SUCCESS)
        return;

    const std::wstring value = command;
    if (value.size() < 3 || value.front() != L'"') return;
    const size_t closing = value.find(L'"', 1);
    if (closing == std::wstring::npos) return;

    const std::filesystem::path target = value.substr(1, closing - 1);
    if (std::filesystem::exists(target)) return;
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kStartupKey, kStartupEntry);
}

bool SaveTrayPreferences(const TrayPreferences& preferences) {
    Settings updated = g_settings;
    updated.tray = preferences;
    if (!SaveSettings(ConfigPath(), updated)) return false;
    g_settings.tray = preferences;
    return true;
}

std::wstring OutputName(IMMDevice* device) {
    PROPVARIANT name;
    PropVariantInit(&name);
    IPropertyStore* properties = nullptr;
    if (device && SUCCEEDED(device->OpenPropertyStore(STGM_READ, &properties))) {
        const ComPtr<IPropertyStore> store(properties);
        store->GetValue(PKEY_Device_FriendlyName, &name);
    }
    std::wstring result = name.vt == VT_LPWSTR && name.pwszVal ? name.pwszVal : L"Audio output";
    PropVariantClear(&name);
    return result;
}

std::vector<OutputDevice> GetOutputDevices() {
    std::vector<OutputDevice> outputs{{g_activeOutput, L"Automatic", OutputMode::Automatic},
        {g_defaultOutput, L"Windows default output", OutputMode::WindowsDefault}};
    auto* enumerator = DeviceEnumerator();
    if (!enumerator) return outputs;
    IMMDeviceCollection* rawDevices = nullptr;
    if (FAILED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &rawDevices))) {
        g_deviceEnumerator.reset();
        return outputs;
    }
    const ComPtr<IMMDeviceCollection> devices(rawDevices);

    UINT count = 0;
    if (FAILED(devices->GetCount(&count))) return outputs;
    for (UINT i = 0; i < count; ++i) {
        IMMDevice* rawDevice = nullptr;
        if (FAILED(devices->Item(i, &rawDevice))) continue;
        const ComPtr<IMMDevice> device(rawDevice);

        LPWSTR rawId = nullptr;
        if (FAILED(device->GetId(&rawId))) continue;
        const ComString id(rawId, CoTaskMemFree);

        auto name = OutputName(device.get());
        if (outputs[0].id == id.get()) outputs[0].name = L"Automatic · " + name;
        outputs.push_back({id.get(), std::move(name)});
    }
    return outputs;
}

int LoadBalanceDevices() {
    g_balanceDevices = GetOutputDevices();
    if (g_settings.mode == OutputMode::Automatic) return 0;
    if (g_settings.mode == OutputMode::WindowsDefault) return 1;
    const auto current = std::find_if(g_balanceDevices.begin() + 2, g_balanceDevices.end(),
        [](const OutputDevice& device) { return device.id == g_settings.output.deviceId; });
    if (current == g_balanceDevices.end()) {
        g_balanceDevices.push_back({g_settings.output.deviceId, L"Previously selected output (unavailable)"});
        return static_cast<int>(g_balanceDevices.size() - 1);
    }
    return static_cast<int>(current - g_balanceDevices.begin());
}

struct BalancePreview {
    std::wstring deviceId;
    OutputMode mode = OutputMode::Fixed;
    // Retain the endpoint and its original levels until Apply, Cancel, or a device switch.
    ComPtr<IMMDevice> endpoint;
    ComPtr<IAudioEndpointVolume> volume;
    float originalLeft = 0.0f;
    float originalRight = 0.0f;
    BalanceMethod method;
    bool targetsLockedDevice = false;
    bool adjusting = false;
    float previewLeft = 1.0f;
    float previewRight = 1.0f;
    int rearChannel = -1;
    float originalRearLeft = 0.0f;
    float originalRearRight = 0.0f;
    float originalMaster = 0.0f;
    int rearBalance = NoRearBalance;
    int fade = 0;
};

BalancePreview g_preview;

constexpr UINT_PTR kSessionRetry = 5;
bool g_retryPending = false;
void ScheduleSessionRetry() {
    if (!g_retryPending)
        g_retryPending = SetTimer(g_speaker.data.hWnd, kSessionRetry, 250, nullptr) != 0;
}

// A temporary Bluetooth preview owns the session gains until Apply or Cancel.
// Retry a failed refresh once. Further recovery waits for a real device/session event.
void RefreshSessions(bool retry = true) {
    const bool preview = g_preview.adjusting && g_preview.method.session;
    const auto& output = g_settings.output;
    const int balance = preview ? BalancePosition(g_preview.previewLeft, g_preview.previewRight)
        : g_method.session ? BalancePosition(output.left, output.right) : 0;
    if (!WindowBalance::Refresh(preview ? g_preview.endpoint.get() : g_currentDevice, balance)) {
        if (retry) ScheduleSessionRetry();
    } else if (g_retryPending) {
        KillTimer(g_speaker.data.hWnd, kSessionRetry);
        g_retryPending = false;
    }
}

// Use actual front-channel levels after the balance lock or preview has run.
// Skip hidden icons and avoid shell updates when rounding gives the same text.
void RefreshBalanceTip(bool registering = false) {
    if (!g_speaker.added && !registering) return;
    float left = 0, right = 0;
    BOOL muted = FALSE;
    // Session balance uses the software ratio. The two device readings are redundant.
    const bool available = g_endpointVolume && SUCCEEDED(g_endpointVolume->GetMute(&muted)) &&
        (g_method.session || (SUCCEEDED(g_endpointVolume->GetChannelVolumeLevelScalar(0, &left)) &&
                              SUCCEEDED(g_endpointVolume->GetChannelVolumeLevelScalar(1, &right))));
    const int position = g_preview.targetsLockedDevice && g_preview.adjusting
        ? BalancePosition(g_preview.previewLeft, g_preview.previewRight)
        : BalancePosition(g_settings.output.left, g_settings.output.right);
    auto label = g_outputName.empty() ? std::wstring(L"Balance") : g_outputName.substr(0, 90);
    if (g_method.session) label = label.substr(0, 78) + L" · Session balance";
    const auto tip = available ? BalanceTip(position, left, right, muted != FALSE, label)
                               : label + L"\nStereo output unavailable";
    if (tip == g_speaker.data.szTip) return;
    if (g_speaker.added) {
        NOTIFYICONDATAW update{};
        update.cbSize = sizeof(update);
        update.hWnd = g_speaker.data.hWnd;
        update.uID = g_speaker.data.uID;
        update.uFlags = NIF_TIP | NIF_SHOWTIP;
        lstrcpynW(update.szTip, tip.c_str(), ARRAYSIZE(update.szTip));
        if (!Shell_NotifyIconW(NIM_MODIFY, &update)) return;
    }
    lstrcpynW(g_speaker.data.szTip, tip.c_str(), ARRAYSIZE(g_speaker.data.szTip));
}

void BalanceSave::Flush(HWND owner) {
    if (!dirty) return;
    KillTimer(owner, Timer);
    dirty = false;
    if (!SaveSettings(ConfigPath(), g_settings)) WarnSave(L"Could not save balance settings");
}

namespace TrayWheel {
constexpr UINT Adjust = WM_APP + 10;
HHOOK hook = nullptr;
RECT bounds{};
HWND surface = nullptr;
BalanceWheel wheel;

void Stop() {
    if (hook) UnhookWindowsHookEx(hook);
    hook = nullptr;
    wheel = {};
}

// Explorer forwards hover notifications but not wheel deltas. Listen only
// during a Balance hover. Keep shell, audio and disk calls out of the hook.
LRESULT CALLBACK Mouse(int code, WPARAM message, LPARAM data) {
    if (code == HC_ACTION && hook) {
        const auto& mouse = *reinterpret_cast<const MSLLHOOKSTRUCT*>(data);
        if (!PtInRect(&bounds, mouse.pt)) {
            Stop();
        } else if (message == WM_MOUSEWHEEL) {
            if (GetAncestor(WindowFromPoint(mouse.pt), GA_ROOT) != surface) {
                Stop();
            } else if (g_endpointVolume || !g_balanceDevices.empty()) {
                const int steps = wheel.Steps(GET_WHEEL_DELTA_WPARAM(mouse.mouseData));
                if (!steps || PostMessageW(g_speaker.data.hWnd, Adjust, static_cast<WPARAM>(steps),
                                           MAKELPARAM(mouse.pt.x, mouse.pt.y))) return 1;
            }
        }
    }
    return CallNextHookEx(nullptr, code, message, data);
}

void Hover() {
    if (hook) return;
    POINT point{};
    if (!g_speaker.Bounds(bounds) || !GetCursorPos(&point) || !PtInRect(&bounds, point)) return;
    surface = GetAncestor(WindowFromPoint(point), GA_ROOT);
    if (surface) hook = SetWindowsHookExW(WH_MOUSE_LL, Mouse, g_nativeModule, 0);
}

void Apply(HWND owner, int steps, POINT point) {
    RECT current{};
    if (!g_speaker.Bounds(current) || !PtInRect(&current, point)) return;
    if (!g_balanceDevices.empty()) {
        g_outputChanged(steps);
        return;
    }
    if (!g_endpointVolume) return;

    auto& output = g_settings.output;
    const int before = BalancePosition(output.left, output.right);
    const int after = BalanceWheel::Move(before, steps);
    if (before == after) return;
    float left, right;
    SliderRatio(after, left, right);
    g_method.Resolve(g_settings.output.deviceId, *g_currentDevice, *g_endpointVolume, left, right);
    const auto result = g_method.session ? ApplySessionBalance(g_currentDevice, left, right)
        : ApplyBalanceRatio(g_endpointVolume, left, right, g_lockedRearChannel, output.rearBalance, output.fade);
    if (result == BalanceResult::Failed) {
        RestoreBalance();
        RefreshBalanceTip();
        Stop();
        Warn(L"Could not adjust balance", L"Check the selected playback device.");
        return;
    }
    output.left = left;
    output.right = right;
    RefreshBalanceTip();
    // Apply every step immediately, but flush bal.txt once per burst.
    BalanceSave::Schedule(owner);
}
}

void ResolvePreview(float left, float right) {
    if (g_preview.targetsLockedDevice) g_preview.method = g_method;
    g_preview.method.Resolve(g_preview.deviceId, *g_preview.endpoint, *g_preview.volume, left, right);
    if (g_preview.targetsLockedDevice) g_method = g_preview.method;
}

BalanceResult ApplyPreviewBalance() {
    ResolvePreview(g_preview.previewLeft, g_preview.previewRight);
    if (g_preview.method.session)
        return ApplySessionBalance(g_preview.endpoint.get(), g_preview.previewLeft, g_preview.previewRight);
    return ApplyBalanceRatio(g_preview.volume.get(), g_preview.previewLeft, g_preview.previewRight,
                             g_preview.rearChannel, g_preview.rearBalance, g_preview.fade);
}

void RefreshAudioEndpoint(HWND owner, bool rebind = false) {
    const auto& id = Route(g_settings.mode);
    const auto device = id.empty() ? ComPtr<IMMDevice>{} : FindActiveEndpoint(id);
    if (!rebind && SameEndpoint(device.get(), g_currentDevice) && CanSetBalance(g_endpointVolume)) {
        RefreshSessions();
        return;
    }

    const bool reopening = rebind && device && SameEndpoint(device.get(), g_currentDevice);
    if (reopening) WindowBalance::Reopen();
    else WindowBalance::Refresh(nullptr, 0);
    CleanupAudio();
    TrayWheel::wheel = {};
    g_outputName = device ? OutputName(device.get()) : L"";
    g_preview.targetsLockedDevice = false;
    if (!device) return;

    const auto volume = OpenEndpointVolume(*device);
    if (!CanSetBalance(volume.get())) {
        if (reopening) WindowBalance::Refresh(nullptr, 0);
        return;
    }
    g_undo.TryRestore(id, *volume);
    OutputBalance initial;
    initial.deviceId = id;
    const bool previewed = g_preview.adjusting && SameEndpoint(g_preview.endpoint.get(), device.get());
    if (previewed) {
        initial.left = g_preview.originalLeft;
        initial.right = g_preview.originalRight;
    } else if (FAILED(volume->GetChannelVolumeLevelScalar(0, &initial.left)) ||
               FAILED(volume->GetChannelVolumeLevelScalar(1, &initial.right))) return;
    auto* callback = RegisterVolumeCallback(owner, volume.get());
    if (!callback) return;

    // Do not apply the last device's ratio to an output we have never adjusted.
    const bool known = g_settings.Profile(id) != nullptr;
    g_settings.SwitchOutput(initial);
    AdoptAudioEndpoint(device.get(), volume.get(), callback);
    g_method = previewed ? g_preview.method : BalanceMethod::ForOutput(id, *device, *volume);
    g_preview.targetsLockedDevice = SameEndpoint(g_preview.endpoint.get(), device.get());
    RefreshSessions();
    if (g_method.session) return;
    const auto result = g_preview.targetsLockedDevice && g_preview.adjusting
        ? ApplyPreviewBalance()
        : known ? RestoreBalance() : BalanceResult::Unchanged;
    if (result == BalanceResult::Failed) {
        if (g_method.session) {
            ScheduleSessionRetry();
            return;
        }
        CleanupAudio();
        g_preview.targetsLockedDevice = false;
    }
}

void EndBalancePreview(bool restore) {
    if (!g_preview.volume) return;
    const bool undoSession = restore && g_preview.adjusting && g_preview.method.session;
    if (restore && g_preview.adjusting && !g_preview.method.session) {
        float master = 0.0f;
        if (g_preview.rearChannel >= 0 && g_preview.originalMaster > 0.0f &&
            SUCCEEDED(g_preview.volume->GetMasterVolumeLevelScalar(&master))) {
            // Preserve the user's master-volume changes while undoing the preview.
            const float scale = master / g_preview.originalMaster;
            const auto level = [scale](float value) { return std::clamp(value * scale, 0.0f, 1.0f); };
            SetBalanceLevels(g_preview.volume.get(), level(g_preview.originalLeft), level(g_preview.originalRight));
            SetBalanceLevels(g_preview.volume.get(), level(g_preview.originalRearLeft),
                             level(g_preview.originalRearRight), g_preview.rearChannel);
        } else if (g_preview.targetsLockedDevice && g_settings.output.rearBalance != NoRearBalance) {
            RestoreBalance();
        } else {
            ApplyBalanceRatio(g_preview.volume.get(), g_preview.originalLeft, g_preview.originalRight);
        }
    }
    const bool refreshTip = restore && g_preview.adjusting && g_preview.targetsLockedDevice;
    g_preview = {};
    if (undoSession) RefreshSessions();
    if (refreshTip) RefreshBalanceTip();
}

const OutputDevice* OutputAt(int selected) {
    return selected >= 0 && static_cast<size_t>(selected) < g_balanceDevices.size()
        ? &g_balanceDevices[static_cast<size_t>(selected)] : nullptr;
}

bool PrepareBalancePreview(const OutputDevice& device) {
    if (device.id.empty() || (device.mode != OutputMode::Fixed && device.id != Route(device.mode))) return false;
    if (g_preview.volume) return g_preview.deviceId == device.id;
    auto endpoint = FindActiveEndpoint(device.id);
    if (!endpoint) return false;
    auto volume = OpenEndpointVolume(*endpoint);
    if (!volume) return false;
    g_undo.TryRestore(device.id, *volume);
    g_preview.deviceId = device.id;
    g_preview.mode = device.mode;
    g_preview.endpoint = std::move(endpoint);
    g_preview.volume = std::move(volume);
    if (!CanSetBalance(g_preview.volume.get())
        || FAILED(g_preview.volume->GetChannelVolumeLevelScalar(0, &g_preview.originalLeft))
        || FAILED(g_preview.volume->GetChannelVolumeLevelScalar(1, &g_preview.originalRight))) {
        EndBalancePreview(false);
        return false;
    }

    g_preview.targetsLockedDevice = SameEndpoint(g_preview.endpoint.get(), g_currentDevice);
    g_preview.method = g_preview.targetsLockedDevice ? g_method
        : BalanceMethod::ForOutput(device.id, *g_preview.endpoint, *g_preview.volume);
    g_preview.rearChannel = FindRearPair(g_preview.endpoint.get(), g_preview.volume.get());
    if (g_preview.rearChannel >= 0 &&
        (FAILED(g_preview.volume->GetChannelVolumeLevelScalar(g_preview.rearChannel, &g_preview.originalRearLeft))
        || FAILED(g_preview.volume->GetChannelVolumeLevelScalar(g_preview.rearChannel + 1, &g_preview.originalRearRight))
        || FAILED(g_preview.volume->GetMasterVolumeLevelScalar(&g_preview.originalMaster)))) {
        g_preview.rearChannel = -1;
    }
    if (g_preview.targetsLockedDevice && g_preview.originalLeft == 0.0f
                                      && g_preview.originalRight == 0.0f) {
        g_preview.originalLeft = g_settings.output.left;
        g_preview.originalRight = g_settings.output.right;
    }
    return true;
}

void PreviewBalance(const OutputDevice* device, int position, int rearBalance, int fade) {
    if (!device || !PrepareBalancePreview(*device)) return;
    SliderRatio(position, g_preview.previewLeft, g_preview.previewRight);
    g_preview.rearBalance = rearBalance;
    g_preview.fade = fade;
    g_preview.adjusting = true;
    if (ApplyPreviewBalance() == BalanceResult::Failed && g_preview.method.session) ScheduleSessionRetry();
    if (g_preview.targetsLockedDevice) RefreshBalanceTip();
}

bool ReadOutputBalance(const OutputDevice* device, int& position, int& rearBalance, int& fade) {
    EndBalancePreview(true);
    rearBalance = NoRearBalance;
    fade = 0;
    if (!device || !PrepareBalancePreview(*device)) return false;
    const auto* profile = g_settings.Profile(device->id);
    position = profile ? BalancePosition(profile->left, profile->right)
                       : BalancePosition(g_preview.originalLeft, g_preview.originalRight);
    if (g_preview.rearChannel >= 0) {
        if (profile && profile->rearBalance != NoRearBalance) {
            rearBalance = profile->rearBalance;
            fade = profile->fade;
        } else {
            rearBalance = BalancePosition(g_preview.originalRearLeft, g_preview.originalRearRight);
            fade = BalancePosition((std::max)(g_preview.originalLeft, g_preview.originalRight),
                                   (std::max)(g_preview.originalRearLeft, g_preview.originalRearRight));
        }
    }
    // Take a fresh snapshot when the user starts moving the slider.
    EndBalancePreview(false);
    return true;
}

// These values cross the native boundary and match the enums in NativeTray.cs.
enum class CommitResult : int { Success, DeviceUnavailable, SaveFailed };
enum class TrayCommand : UINT {
    Restore = 1,
    Configure = 2,
    Exit = 4,
    SelectSpeaker = 5,
    ToggleNotifications = 6,
    ToggleStartup = 7,
    ToggleWindowBalance = 8,
    ToggleMicMute = 9,
    ToggleMicRing = 10,
    ToggleAutoMute = 11,
    SelectMicrophone = 12,
    SelectBoth = 13,
    ToggleUnmutePrompts = 14,
    ToggleAllMicrophones = 15,
    ToggleMuteGlow = 16,
};

constexpr UINT kMicrophoneIconOption = 1;
constexpr UINT kNotifyOption = 2;
constexpr UINT kStartupOption = 4;
constexpr UINT kPanWindowsOption = 8;
constexpr UINT kMicRingOption = 16;
constexpr UINT kAutoMuteOption = 32;
constexpr UINT kSpeakerIconOption = 64;
constexpr UINT kUnmutePromptsOption = 128;
constexpr UINT kAllMicrophonesOption = 256;
constexpr UINT kMuteGlowOption = 512;
static_assert(kMuteGlowOption == 512);
static_assert(static_cast<unsigned>(TrayCommand::ToggleMuteGlow) == 16);
static_assert(kAllMicrophonesOption == 256);
static_assert(static_cast<unsigned>(TrayCommand::ToggleAllMicrophones) == 15);

// Pin every value so a reordering here fails the build instead of the app.
static_assert(static_cast<int>(CommitResult::Success) == 0);
static_assert(static_cast<int>(CommitResult::DeviceUnavailable) == 1);
static_assert(static_cast<int>(CommitResult::SaveFailed) == 2);
static_assert(static_cast<unsigned>(TrayCommand::Restore) == 1);
static_assert(static_cast<unsigned>(TrayCommand::Configure) == 2);
static_assert(static_cast<unsigned>(TrayCommand::Exit) == 4);
static_assert(static_cast<unsigned>(TrayCommand::SelectSpeaker) == 5);
static_assert(static_cast<unsigned>(TrayCommand::ToggleNotifications) == 6);
static_assert(static_cast<unsigned>(TrayCommand::ToggleStartup) == 7);
static_assert(static_cast<unsigned>(TrayCommand::ToggleWindowBalance) == 8);
static_assert(static_cast<unsigned>(TrayCommand::ToggleMicMute) == 9);
static_assert(kMicrophoneIconOption == 1);
static_assert(kNotifyOption == 2);
static_assert(kStartupOption == 4);
static_assert(kPanWindowsOption == 8);
static_assert(kMicRingOption == 16);
static_assert(kAutoMuteOption == 32);
static_assert(kSpeakerIconOption == 64);
static_assert(kUnmutePromptsOption == 128);
static_assert(static_cast<unsigned>(TrayCommand::ToggleUnmutePrompts) == 14);
static_assert(static_cast<unsigned>(TrayCommand::SelectMicrophone) == 12);
static_assert(static_cast<unsigned>(TrayCommand::SelectBoth) == 13);
static_assert(static_cast<unsigned>(TrayCommand::ToggleAutoMute) == 11);
static_assert(static_cast<unsigned>(TrayCommand::ToggleMicRing) == 10);

CommitResult CommitBalance(HWND owner, const OutputDevice* device, int position, int rearBalance, int fade) {
    if (!device || !PrepareBalancePreview(*device))
        return CommitResult::DeviceUnavailable;

    // The selected device can disappear or change while the popup is open.
    const auto current = FindActiveEndpoint(device->id);
    const bool same = SameEndpoint(current.get(), g_preview.endpoint.get());
    const bool supportsRear = rearBalance == NoRearBalance || (same && g_preview.rearChannel >= 0
        && FindRearPair(current.get(), g_preview.volume.get()) == g_preview.rearChannel);
    if (!same || !supportsRear) {
        EndBalancePreview(true);
        return CommitResult::DeviceUnavailable;
    }

    // Resolve before copying settings so Apply cannot discard a newly measured result.
    float left, right;
    SliderRatio(position, left, right);
    ResolvePreview(left, right);
    Settings updated = g_settings;
    updated.mode = device->mode;
    updated.SwitchOutput(OutputBalance{device->id});
    auto& output = updated.output;
    output.rearBalance = rearBalance;
    output.fade = fade;
    output.left = left;
    output.right = right;

    auto* callback = RegisterVolumeCallback(owner, g_preview.volume.get());
    if (!callback) return CommitResult::DeviceUnavailable;

    // Keep the existing lock until the preview has been applied and saved successfully.
    const auto result = g_preview.method.session
        ? ApplySessionBalance(g_preview.endpoint.get(), output.left, output.right)
        : ApplyBalanceRatio(g_preview.volume.get(), output.left, output.right, g_preview.rearChannel,
                            output.rearBalance, output.fade);
    const bool applied = result != BalanceResult::Failed;
    if (!applied || !SaveSettings(ConfigPath(), updated)) {
        g_preview.volume->UnregisterControlChangeNotify(callback);
        callback->Release();
        g_preview.adjusting = true;
        EndBalancePreview(true);
        return applied ? CommitResult::SaveFailed : CommitResult::DeviceUnavailable;
    }

    AdoptAudioEndpoint(g_preview.endpoint.get(), g_preview.volume.get(), callback);
    g_method = g_preview.method;
    g_settings = std::move(updated);
    g_outputName = OutputName(g_currentDevice);
    EndBalancePreview(false);
    RefreshBalanceTip();
    RefreshSessions();
    return CommitResult::Success;
}

POINT BalancePopupPosition(POINT anchor, LONG width, LONG height) {
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (!GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &monitor)
        && !SystemParametersInfoW(SPI_GETWORKAREA, 0, &monitor.rcWork, 0)) {
        return anchor;
    }

    const RECT& work = monitor.rcWork;
    constexpr LONG gap = 8;
    const LONG rightmost = (std::max)(work.left, work.right - width);
    const LONG bottommost = (std::max)(work.top, work.bottom - height);
    const LONG left = anchor.x < work.left ? work.left : anchor.x - width;
    const LONG above = anchor.y - height - gap;
    const LONG top = above < work.top ? anchor.y + gap : above;
    return {std::clamp(left, work.left, rightmost),
            std::clamp(top, work.top, bottommost)};
}

#define BALANCE_EXPORT extern "C" __declspec(dllexport)

BALANCE_EXPORT int BeginBalanceEdit() { return LoadBalanceDevices(); }
BALANCE_EXPORT BOOL RefreshBalanceDevices(int selected) {
    const auto* device = OutputAt(selected);
    if (!device || device->mode == OutputMode::Fixed || device->id == Route(device->mode)) return FALSE;
    EndBalancePreview(true);
    LoadBalanceDevices();
    return TRUE;
}
BALANCE_EXPORT int BalanceDeviceCount() { return static_cast<int>(g_balanceDevices.size()); }
BALANCE_EXPORT const wchar_t* BalanceDeviceName(int index) {
    const auto* device = OutputAt(index);
    return device ? device->name.c_str() : nullptr;
}
BALANCE_EXPORT BOOL ReadBalanceDevice(int index, int* position, int* rearBalance, int* fade) {
    return position && rearBalance && fade && ReadOutputBalance(OutputAt(index), *position, *rearBalance, *fade);
}
BALANCE_EXPORT void PreviewBalanceDevice(int index, int position, int rearBalance, int fade) {
    PreviewBalance(OutputAt(index), position, rearBalance, fade);
}
BALANCE_EXPORT int ApplyBalanceDevice(HWND owner, int index, int position, int rearBalance, int fade) {
    return static_cast<int>(CommitBalance(owner, OutputAt(index), position, rearBalance, fade));
}
BALANCE_EXPORT void EndBalanceEdit() {
    EndBalancePreview(true);
    g_balanceDevices.clear();
}

BALANCE_EXPORT BOOL IsBalanceTrayIconPoint(LONG x, LONG y) {
    RECT bounds{};
    return g_speaker.Bounds(bounds) && PtInRect(&bounds, {x, y});
}
BALANCE_EXPORT void PositionBalancePopup(HWND window, LONG x, LONG y) {
    RECT bounds{};
    if (GetWindowRect(window, &bounds)) {
        const POINT position = BalancePopupPosition({x, y}, bounds.right - bounds.left, bounds.bottom - bounds.top);
        SetWindowPos(window, nullptr, position.x, position.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

int RegisteredMicTrayId() {
    return g_microphone.added && !g_micDecorated ? static_cast<int>(g_microphone.data.uID) : 0;
}

// Called on the tray thread. Never send a shortcut based solely on a stale
// accessibility snapshot. Check the actual icon, foreground and user input again.
BALANCE_EXPORT BOOL TrayIconCenter(int uid, int* x, int* y) {
    const auto* entry = uid == 1 ? &g_speaker : uid == 2 && RegisteredMicTrayId() ? &g_microphone : nullptr;
    RECT rect{};
    if (!entry || !entry->Bounds(rect) || IsRectEmpty(&rect)) return FALSE;
    *x = rect.left + (rect.right - rect.left) / 2;
    *y = rect.top + (rect.bottom - rect.top) / 2;
    return TRUE;
}

BALANCE_EXPORT BOOL MoveTrayIconRight(int uid, HWND bar, int x, int y, DWORD lastInput) {
    int currentX, currentY;
    LASTINPUTINFO info{sizeof(info), 0};
    if (!TrayIconCenter(uid, &currentX, &currentY) || currentX != x || currentY != y ||
        !bar || bar != FindWindowW(L"Shell_TrayWnd", nullptr) ||
        (GetWindowLongW(bar, GWL_EXSTYLE) & WS_EX_LAYOUTRTL)) return FALSE;
    for (int key : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_CONTROL, VK_SHIFT, VK_MENU,
                    VK_LWIN, VK_RWIN, VK_RIGHT})
        if (GetAsyncKeyState(key) & 0x8000) return FALSE;

    INPUT keys[6]{};
    const WORD codes[] = {VK_LMENU, VK_LSHIFT, VK_RIGHT, VK_RIGHT, VK_LSHIFT, VK_LMENU};
    for (int i = 0; i < 6; ++i) {
        keys[i].type = INPUT_KEYBOARD;
        keys[i].ki.wVk = codes[i];
        keys[i].ki.dwFlags = (i >= 3 ? KEYEVENTF_KEYUP : 0) |
                             (codes[i] == VK_RIGHT ? KEYEVENTF_EXTENDEDKEY : 0);
    }
    if (GetForegroundWindow() != bar || !GetLastInputInfo(&info) || info.dwTime != lastInput)
        return FALSE;
    const UINT sent = SendInput(6, keys, sizeof(INPUT));
    if (sent && sent < 6) {
        const UINT start = sent < 3 ? 6 - sent : sent;
        SendInput(6 - start, keys + start, sizeof(INPUT));
    }
    return sent == 6;
}

BALANCE_EXPORT void FocusTrayIcon() {
    auto& entry = RegisteredMicTrayId() && (g_menuFromMic || !g_speaker.added) ? g_microphone : g_speaker;
    if (entry.added) Shell_NotifyIconW(NIM_SETFOCUS, &entry.data);
}

void ShowBalanceWindow(HWND owner, POINT anchor) {
    if (g_showBalancePopup) g_showBalancePopup(owner, anchor.x, anchor.y);
}

void ShowRestoreNotice(HWND owner) {
    if (g_showRestoreNotice) g_showRestoreNotice(owner);
}

void ShowTrayMenu(HWND hwnd) {
    POINT position{};
    if (GetCursorPos(&position)) g_showTrayPopup(hwnd, position.x, position.y);
}

BALANCE_EXPORT UINT GetTrayOptions() {
    const auto& tray = g_settings.tray;
    return (tray.icons != TrayIcons::Speaker ? kMicrophoneIconOption : 0u)
        | (tray.icons != TrayIcons::Microphone ? kSpeakerIconOption : 0u)
        | (tray.muteGlow ? kMuteGlowOption : 0u)
        | (tray.allMicrophones ? kAllMicrophonesOption : 0u)
        | (tray.unmutePrompts ? kUnmutePromptsOption : 0u)
        | (tray.notifyOnRestore ? kNotifyOption : 0u)
        | (StartsAtSignIn() ? kStartupOption : 0u) | (tray.panWindows ? kPanWindowsOption : 0u)
        | (tray.micRing ? kMicRingOption : 0u) | (tray.autoMute ? kAutoMuteOption : 0u);
}

constexpr bool ValidMuteShortcut(UINT modifiers, UINT key) {
    // Use two or more modifiers to avoid intercepting normal typing and editing.
    const bool validModifiers = modifiers == (MOD_CONTROL | MOD_ALT) ||
        modifiers == (MOD_CONTROL | MOD_SHIFT) || modifiers == (MOD_ALT | MOD_SHIFT) ||
        modifiers == (MOD_CONTROL | MOD_ALT | MOD_SHIFT);
    return validModifiers && ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9') ||
                              (key >= VK_F1 && key <= VK_F11));
}

static_assert(ValidMuteShortcut(MOD_CONTROL | MOD_ALT, 'M'));
static_assert(!ValidMuteShortcut(0, 'M') && !ValidMuteShortcut(MOD_CONTROL | MOD_ALT, VK_F12));

BALANCE_EXPORT BOOL GetMuteShortcut(UINT* modifiers, UINT* key) {
    *modifiers = g_settings.tray.muteModifiers;
    *key = g_settings.tray.muteKey;
    return g_muteHotkeyId != 0;
}

// Keep the previous registration until both the new binding and the save succeed.
BALANCE_EXPORT int SetMuteShortcut(UINT modifiers, UINT key) {
    auto preferences = g_settings.tray;
    if (g_muteHotkeyId && preferences.muteModifiers == modifiers && preferences.muteKey == key)
        return 0;
    const HWND owner = g_speaker.data.hWnd;
    const int next = key ? (g_muteHotkeyId == 1 ? 2 : 1) : 0;
    if (key && (!ValidMuteShortcut(modifiers, key) ||
                !RegisterHotKey(owner, next, modifiers | MOD_NOREPEAT, key))) return 1;
    preferences.muteModifiers = key ? modifiers : 0;
    preferences.muteKey = key;
    if (!SaveTrayPreferences(preferences)) {
        if (next) UnregisterHotKey(owner, next);
        return 2;
    }
    if (g_muteHotkeyId) UnregisterHotKey(owner, g_muteHotkeyId);
    g_muteHotkeyId = next;
    return 0;
}

BALANCE_EXPORT int GetMicMute() {
    return g_micState;
}

HICON CreateMicIcon(int state, Capture capture) {
    const bool muted = state == 1;
    int id = muted ? IDI_MIC_UNKNOWN_MUTED : IDI_MIC_UNKNOWN;
    if (capture == Capture::Active) id = muted ? IDI_MIC_ACTIVE_MUTED : IDI_MIC_ACTIVE;
    if (capture == Capture::Idle) id = muted ? IDI_MIC_IDLE_MUTED : IDI_MIC_IDLE;
    return static_cast<HICON>(LoadImageW(g_nativeModule, MAKEINTRESOURCEW(id), IMAGE_ICON,
                                         GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
}

BALANCE_EXPORT HICON CurrentMicIcon() {
    if (!g_microphone.data.hIcon) g_microphone.data.hIcon = CreateMicIcon(g_micState, g_capture);
    return g_microphone.data.hIcon;
}

bool ShowMicrophone(bool visible, bool changed = false) {
    if (!visible) return g_microphone.SetVisible(false);
    // Leave the registration in place while Explorer supplies the hit target.
    auto& data = g_microphone.data;
    data.uFlags |= NIF_STATE;
    data.dwStateMask = NIS_HIDDEN;
    data.dwState = g_micDecorated ? NIS_HIDDEN : 0;
    if (!changed && g_microphone.added) return true;
    if (!CurrentMicIcon()) return false;
    std::wstring tip = g_capture == Capture::Active ? L"Microphone in use" :
        g_capture == Capture::Idle ? L"Microphone idle" : L"Microphone activity unknown";
    if (g_muteUnconfirmed) tip += L" - mute lock on, microphone may be live";
    else tip += g_micState < 0 ? L" - mute unavailable" : g_micState ? L" - muted" : L" - unmuted";
    lstrcpyW(g_microphone.data.szTip, tip.c_str());
    if (!g_microphone.SetVisible(true, changed)) return false;
    // Defer until icon registration and any pending Settings save have completed.
    if (!g_micDecorated && (!g_settings.tray.micPlacementAttempted ||
        (g_speaker.added && !g_settings.tray.balancePlacementAttempted)))
        PostMessageW(data.hWnd, kPlaceIcons, 0, 0);
    return true;
}

bool ApplyTrayIcons(TrayIcons icons) {
    if (icons == TrayIcons::Microphone) TrayWheel::Stop();
    // Add the replacement before withdrawing the old icon.
    if (icons == TrayIcons::Microphone)
        return ShowMicrophone(true) && g_speaker.SetVisible(false);
    if (!g_speaker.added) RefreshBalanceTip(true);
    const bool speaker = g_speaker.SetVisible(true);
    if (speaker && !g_settings.tray.balancePlacementAttempted)
        PostMessageW(g_speaker.data.hWnd, kPlaceIcons, 0, 0);
    if (icons == TrayIcons::Speaker) return speaker && ShowMicrophone(false);
    return ShowMicrophone(true) && speaker;
}

constexpr bool ShowMuteGlow(bool enabled, Capture capture, int mute) {
    return enabled && capture == Capture::Active && mute == 1;
}

static_assert(ShowMuteGlow(true, Capture::Active, 1));
static_assert(!ShowMuteGlow(true, Capture::Idle, 1));
static_assert(!ShowMuteGlow(true, Capture::Unknown, 1));
static_assert(!ShowMuteGlow(true, Capture::Active, 0));
static_assert(!ShowMuteGlow(true, Capture::Active, -1));
static_assert(!ShowMuteGlow(false, Capture::Active, 1));

void RefreshMuteGlow(bool rebuild = false) {
    const bool visible = ShowMuteGlow(g_settings.tray.muteGlow, g_capture, g_micState);
    if (!MuteGlow::Update(g_nativeModule, visible, rebuild))
        Warn(L"Mute glow unavailable", L"Windows could not display the red glow during muted recording.");
}

// Windows can keep its privacy button after the last capture session ends.
// Stay on that same button until Explorer removes it. Never start an idle
// overlay from a generic privacy notification.
constexpr int OverlayState(TrayIcons icons, Capture capture, int mute, bool decorated) {
    if (mute < 0) return -1;
    if (capture == Capture::Active) return 2 | mute;
    return decorated && capture == Capture::Idle && icons != TrayIcons::Speaker ? mute : -1;
}
static_assert(OverlayState(TrayIcons::Both, Capture::Idle, 0, false) == -1);
static_assert(OverlayState(TrayIcons::Both, Capture::Active, 0, false) == 2);
static_assert(OverlayState(TrayIcons::Both, Capture::Idle, 0, true) == 0);
static_assert(OverlayState(TrayIcons::Microphone, Capture::Idle, 1, true) == 1);
static_assert(OverlayState(TrayIcons::Speaker, Capture::Idle, 0, true) == -1);
static_assert(OverlayState(TrayIcons::Speaker, Capture::Active, 1, false) == 3);
static_assert(OverlayState(TrayIcons::Both, Capture::Unknown, 0, true) == -1);
static_assert(OverlayState(TrayIcons::Both, Capture::Active, -1, true) == -1);

BALANCE_EXPORT int MicOverlayState() {
    return OverlayState(g_settings.tray.icons, g_capture, g_micState, g_micDecorated);
}

void UpdateMicState(Capture capture, int state, bool unconfirmed = false) {
    if (capture == g_capture && state == g_micState && unconfirmed == g_muteUnconfirmed) return;
    g_muteUnconfirmed = unconfirmed;
    g_capture = capture;
    g_micState = state;
    RefreshMuteGlow();
    if (g_microphone.data.hIcon) DestroyIcon(g_microphone.data.hIcon);
    g_microphone.data.hIcon = nullptr;
    if (MicOverlayState() < 0) g_micDecorated = false;
    if (g_settings.tray.icons != TrayIcons::Speaker) ShowMicrophone(true, true);
}

BALANCE_EXPORT UINT PendingMicPrompt() {
    return AudioMonitor::PendingPrompt();
}

BALANCE_EXPORT int MicPromptProcesses(UINT token, DWORD* ids, int capacity) {
    return AudioMonitor::PromptProcesses(token, ids, capacity);
}

BALANCE_EXPORT void AcceptMicPrompt(UINT token) {
    AudioMonitor::AcceptPrompt(token);
}

BALANCE_EXPORT BOOL SetMicDecorated(BOOL decorated) {
    if (decorated && MicOverlayState() < 0) return FALSE;
    if (g_micDecorated == (decorated != FALSE)) return TRUE;
    g_micDecorated = decorated != FALSE;
    return g_settings.tray.icons == TrayIcons::Speaker || ShowMicrophone(true, true);
}

BALANCE_EXPORT void ExecuteTrayCommand(HWND hwnd, UINT selected, LONG x, LONG y) {
    switch (static_cast<TrayCommand>(selected)) {
    case TrayCommand::Restore:
        if (RestoreBalance() == BalanceResult::Failed)
            Warn(L"Could not restore balance", L"Check that the selected audio output is connected and available.");
        RefreshBalanceTip();
        break;
    case TrayCommand::Configure:
        ShowBalanceWindow(hwnd, {x, y});
        break;
    case TrayCommand::Exit:
        g_shutdownApp();
        break;
    case TrayCommand::SelectSpeaker:
    case TrayCommand::SelectMicrophone:
    case TrayCommand::SelectBoth: {
        auto preferences = g_settings.tray;
        const auto command = static_cast<TrayCommand>(selected);
        preferences.icons = command == TrayCommand::SelectSpeaker ? TrayIcons::Speaker :
            command == TrayCommand::SelectMicrophone ? TrayIcons::Microphone : TrayIcons::Both;
        // Only explicitly removing an icon arms its next placement.
        if (preferences.icons == TrayIcons::Microphone) preferences.balancePlacementAttempted = false;
        if (preferences.icons == TrayIcons::Speaker) preferences.micPlacementAttempted = false;
        if (!ApplyTrayIcons(preferences.icons)) {
            ApplyTrayIcons(g_settings.tray.icons);
            Warn(L"Could not change tray icons", L"Windows could not apply the selected tray icons. Try again.");
        } else if (!SaveTrayPreferences(preferences)) {
            ApplyTrayIcons(g_settings.tray.icons);
            WarnSave(L"Could not save the tray setting");
        }
        break;
    }
    case TrayCommand::ToggleNotifications: {
        auto preferences = g_settings.tray;
        preferences.notifyOnRestore = !preferences.notifyOnRestore;
        if (!SaveTrayPreferences(preferences))
            WarnSave(L"Could not save the notification setting");
        break;
    }
    case TrayCommand::ToggleStartup:
        if (!SetStartAtSignIn(!StartsAtSignIn())) {
            Warn(L"Could not change startup settings", L"Windows could not update whether Audio Balance Lock starts at sign-in.");
        }
        break;
    case TrayCommand::ToggleWindowBalance: {
        auto preferences = g_settings.tray;
        const bool enable = !preferences.panWindows;
        preferences.panWindows = enable;
        if (enable && !WindowBalance::Start(hwnd, g_settings.windowPanStrength, g_showMoveNotice)) {
            Warn(L"Window balance unavailable", L"Windows could not start tracking window positions.");
            break;
        }
        if (!SaveTrayPreferences(preferences)) {
            if (enable) WindowBalance::StopTracking();
            WarnSave(L"Could not save the window balance setting");
            break;
        }
        if (!enable) WindowBalance::StopTracking();
        else RefreshSessions();
        break;
    }
    case TrayCommand::ToggleUnmutePrompts: {
        auto preferences = g_settings.tray;
        preferences.unmutePrompts = !preferences.unmutePrompts;
        if (SaveTrayPreferences(preferences)) {
            AudioMonitor::SetUnmutePrompts(preferences.unmutePrompts);
            if (!preferences.unmutePrompts) g_micChanged();
        } else {
            WarnSave(L"Could not save the unmute prompt setting");
        }
        break;
    }
    case TrayCommand::ToggleMuteGlow: {
        auto preferences = g_settings.tray;
        preferences.muteGlow = !preferences.muteGlow;
        if (SaveTrayPreferences(preferences)) RefreshMuteGlow();
        else WarnSave(L"Could not save the mute glow setting");
        break;
    }
    case TrayCommand::ToggleAllMicrophones: {
        auto preferences = g_settings.tray;
        preferences.allMicrophones = !preferences.allMicrophones;
        if (SaveTrayPreferences(preferences)) {
            g_micBinding = 0;
            UpdateMicState(Capture::Unknown, -1);
            AudioMonitor::SetAllMicrophones(preferences.allMicrophones);
        } else {
            WarnSave(L"Could not save the microphone scope");
        }
        break;
    }
    case TrayCommand::ToggleAutoMute: {
        auto preferences = g_settings.tray;
        preferences.autoMute = !preferences.autoMute;
        if (SaveTrayPreferences(preferences))
            AudioMonitor::SetAutoMute(preferences.autoMute);
        else
            WarnSave(L"Could not save the auto-mute setting");
        break;
    }
    case TrayCommand::ToggleMicRing: {
        auto preferences = g_settings.tray;
        preferences.micRing = !preferences.micRing;
        if (!SaveTrayPreferences(preferences))
            WarnSave(L"Could not save the red mic overlay setting");
        break;
    }
    case TrayCommand::ToggleMicMute:
        if (g_micState >= 0) AudioMonitor::SetMicMute(g_micState == 0, g_micBinding);
        else Warn(L"Microphone unavailable", L"Check that a microphone is connected and enabled in Windows.");
        break;
    }
}

BALANCE_EXPORT void MicRingClick(BOOL menu, LONG x, LONG y) {
    if (MicOverlayState() < 0) return;
    if (menu) {
        g_menuFromMic = true;
        g_showTrayPopup(g_microphone.data.hWnd, x, y);
    } else {
        ExecuteTrayCommand(g_microphone.data.hWnd, static_cast<UINT>(TrayCommand::ToggleMicMute), x, y);
    }
}

void HandleTrayIconEvent(HWND hwnd, WPARAM wParam, LPARAM lParam, bool mic) {
    const auto& entry = mic ? g_microphone : g_speaker;
    if (!entry.added || (mic && g_micDecorated)) return;
    const bool version4 = entry.version4;
    const UINT event = version4 ? LOWORD(lParam) : static_cast<UINT>(lParam);
    if (version4 && HIWORD(lParam) != entry.data.uID) return;

    if (!mic && (event == WM_MOUSEMOVE || event == NIN_POPUPOPEN)) {
        TrayWheel::Hover();
        return;
    }
    const bool select = version4 ? (event == NIN_SELECT || event == NIN_KEYSELECT)
                                 : event == WM_LBUTTONUP;
    if (select) {
        if (mic) {
            ExecuteTrayCommand(hwnd, static_cast<UINT>(TrayCommand::ToggleMicMute), 0, 0);
        } else {
            POINT anchor{GET_X_LPARAM(wParam), GET_Y_LPARAM(wParam)};
            if (version4 || GetCursorPos(&anchor)) ShowBalanceWindow(hwnd, anchor);
        }
        return;
    }
    if (event != (version4 ? WM_CONTEXTMENU : WM_RBUTTONUP)) return;
    RECT bounds{};
    g_menuFromMic = mic;
    if (entry.Bounds(bounds))
        g_showTrayPopup(hwnd, bounds.right, bounds.top);
    else
        ShowTrayMenu(hwnd);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == kPlaceIcons) {
        auto& tray = g_settings.tray;
        const bool mic = tray.icons != TrayIcons::Speaker;
        const bool balance = tray.icons != TrayIcons::Microphone;
        // Wait for both registrations and for the call overlay to give back the mic.
        if ((mic && !RegisteredMicTrayId()) || (balance && !g_speaker.added)) return 0;
        if ((mic && !tray.micPlacementAttempted) || (balance && !tray.balancePlacementAttempted)) {
            if (mic) tray.micPlacementAttempted = true;
            if (balance) tray.balancePlacementAttempted = true;
            if (SaveSettings(ConfigPath(), g_settings)) g_placeIcons();
        }
        return 0;
    }
    if (msg == TrayWheel::Adjust) {
        TrayWheel::Apply(hwnd, static_cast<short>(wParam), {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
        return 0;
    }
    if (msg == WM_TIMER && wParam == BalanceSave::Timer) {
        BalanceSave::Flush(hwnd);
        return 0;
    }
    if (msg == WM_HOTKEY && g_muteHotkeyId && wParam == static_cast<WPARAM>(g_muteHotkeyId)) {
        ExecuteTrayCommand(hwnd, static_cast<UINT>(TrayCommand::ToggleMicMute), 0, 0);
        return 0;
    }
    if (msg == kOpenMenuMessage) {
        ShowTrayMenu(hwnd);
        return 0;
    }
    if (msg == kTrayMessage || msg == kMicMessage) {
        HandleTrayIconEvent(hwnd, wParam, lParam, msg == kMicMessage);
        return 0;
    }
    if (msg == kRestoreMessage) {
        if (!g_callback || !g_callback->Consume(wParam)) return 0;
        if (g_method.session) {
            RefreshBalanceTip();
            return 0;
        }
        BalanceResult result;
        if (g_preview.adjusting && g_preview.targetsLockedDevice) {
            result = ApplyPreviewBalance();
        } else {
            result = RestoreBalance();
            if (result == BalanceResult::Changed && g_settings.tray.notifyOnRestore) ShowRestoreNotice(hwnd);
        }
        if (result == BalanceResult::Failed) {
            CleanupAudio();
            g_preview.targetsLockedDevice = false;
            AudioMonitor::Reconnect();
        }
        RefreshBalanceTip();
        return 0;
    }
    if (msg == WM_DISPLAYCHANGE) WindowBalance::DisplayChanged();
    if (msg == WM_TIMER && wParam == WindowBalance::MoveTimer) {
        if (!WindowBalance::UpdatePositions()) ScheduleSessionRetry();
        return 0;
    }
    if (msg == AudioMonitor::ChannelsChanged) {
        AudioMonitor::AcknowledgeChannels();
        if (!WindowBalance::VerifyLevels()) ScheduleSessionRetry();
        return 0;
    }
    if (msg == WM_TIMER && wParam == kSessionRetry) {
        KillTimer(hwnd, kSessionRetry);
        g_retryPending = false;
        WindowBalance::Reopen();
        RefreshSessions(false);
        return 0;
    }
    if (msg == AudioMonitor::PlaybackChanged || msg == kForegroundChanged) {
        const bool rebind = msg == AudioMonitor::PlaybackChanged && AudioMonitor::AcknowledgePlayback();
        const bool changed = UpdateRoute();
        if (!changed && msg == kForegroundChanged) return 0;
        if (changed && g_preview.volume && g_preview.mode != OutputMode::Fixed &&
            g_preview.deviceId != Route(g_preview.mode))
            EndBalancePreview(true);
        if (msg == AudioMonitor::PlaybackChanged || g_settings.mode == OutputMode::Automatic)
            RefreshAudioEndpoint(hwnd, rebind);
        RefreshBalanceTip();
        if (changed && !g_balanceDevices.empty()) g_outputChanged(0);
        return 0;
    }
    if (msg == AudioMonitor::MonitorStopped) {
        if (!g_endpointVolume) RefreshAudioEndpoint(hwnd);
        RefreshBalanceTip();
        g_micBinding = 0;
        UpdateMicState(Capture::Unknown, -1);
        g_micChanged();
        Warn(L"Audio monitoring stopped", L"The microphone mute lock is unavailable. Restart Audio Balance Lock.", TRUE);
        return 0;
    }
    if (msg == AudioMonitor::MuteWatchFailed) {
        Warn(L"Microphone notifications unavailable", L"The mute lock may miss changes. Check the microphone mute state before speaking.", TRUE);
        return 0;
    }
    if (msg == AudioMonitor::MuteFailed) {
        const auto message = wParam
            ? L"The mute lock is still on, but a microphone may be live. Windows could not confirm mute after several attempts. Check the microphone before speaking."
            : L"Windows could not unmute one or more microphones.";
        Warn(wParam ? L"Could not mute all microphones" : L"Could not unmute microphones", message, TRUE);
        return 0;
    }
    if (msg == AudioMonitor::MicChangedMessage) {
        g_micBinding = static_cast<UINT>(wParam);
        UpdateMicState(AudioMonitor::StatusCapture(lParam), AudioMonitor::StatusMute(lParam),
                       AudioMonitor::StatusUnconfirmed(lParam));
        g_micChanged();
        return 0;
    }
    if (msg == WM_POWERBROADCAST && wParam == PBT_APMRESUMEAUTOMATIC) {
        g_undo = {};
        AudioMonitor::Reconnect();
    }
    if (msg == WM_DISPLAYCHANGE) {
        RefreshMuteGlow(true);
        if (g_settings.tray.micRing) g_micChanged();
    }
    if (g_taskbarCreated && msg == g_taskbarCreated) {
        TrayWheel::Stop();
        g_speaker.added = g_microphone.added = false;
        g_micDecorated = false;
        ApplyTrayIcons(g_settings.tray.icons);
        if (g_settings.tray.micRing) g_micChanged();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

BALANCE_EXPORT int RunBalanceTray(BOOL startedWithWindows, ShowPopupCallback showBalance,
                                 AppCallback runApp, AppCallback shutdownApp,
                                 ShowNoticeCallback showNotice, ShowPopupCallback showMenu,
                                 WindowBalance::MoveNotice showMoveNotice, AppCallback micChanged,
                                 WarningCallback showWarning, AppCallback placeIcons, PlaybackCallback outputChanged) {
    g_outputChanged = outputChanged;
    g_placeIcons = placeIcons;
    g_showWarning = showWarning;
    g_micChanged = micChanged;
    const HINSTANCE hInstance = g_nativeModule;
    g_showBalancePopup = showBalance;
    g_showTrayPopup = showMenu;
    g_shutdownApp = shutdownApp;
    g_showRestoreNotice = showNotice;
    g_showMoveNotice = showMoveNotice;
    const HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\AudioBalanceLock.Tray");
    const DWORD lockError = GetLastError();
    const std::unique_ptr<void, decltype(&CloseHandle)> instanceLock(mutex, CloseHandle);
    if (!instanceLock) return 1;
    if (lockError == ERROR_ALREADY_EXISTS) {
        if (startedWithWindows) return 0;
        for (int attempt = 0; attempt < 30; ++attempt) {
            if (HWND running = FindWindowW(kTrayWindowClass, nullptr)) {
                DWORD processId = 0;
                GetWindowThreadProcessId(running, &processId);
                if (processId) AllowSetForegroundWindow(processId);
                return PostMessageW(running, kOpenMenuMessage, 0, 0) ? 0 : 1;
            }
            Sleep(30);
        }
        return 1;
    }

    PruneStaleStartupEntry();

    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    g_settings = LoadSettings(ConfigPath());
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = kTrayWindowClass;
    if (!RegisterClassW(&wc)) {
        CoUninitialize();
        return 1;
    }
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0,
                              nullptr, nullptr, hInstance, nullptr);
    if (!hwnd) {
        CoUninitialize();
        return 1;
    }
    if (g_settings.tray.panWindows && !WindowBalance::Start(hwnd, g_settings.windowPanStrength, g_showMoveNotice)) {
        g_settings.tray.panWindows = false;
        Warn(L"Window balance unavailable", L"Windows could not start tracking window positions.");
    }
    // Migrate the old "default" ratio to the physical default once. The
    // session worker publishes the actual playback route after startup.
    if (auto device = FindActiveEndpoint(L"default")) {
        LPWSTR id = nullptr;
        if (SUCCEEDED(device->GetId(&id))) {
            g_activeOutput = g_defaultOutput = id;
            CoTaskMemFree(id);
            if (g_settings.output.deviceId == L"default") g_settings.output.deviceId = g_defaultOutput;
        }
    }
    g_speaker.Initialize(hwnd, 1, kTrayMessage);
    // Wait for the session snapshot before applying any automatic profiles.
    if (g_settings.mode != OutputMode::Automatic) RefreshAudioEndpoint(hwnd);

    g_microphone.Initialize(hwnd, 2, kMicMessage);
    const auto iconPath = ConfigPath().parent_path() / L"app.ico";
    const int iconWidth = GetSystemMetrics(SM_CXSMICON);
    const int iconHeight = GetSystemMetrics(SM_CYSMICON);
    HICON trayImage = static_cast<HICON>(LoadImageW(nullptr, iconPath.c_str(), IMAGE_ICON,
                                                   iconWidth, iconHeight, LR_LOADFROMFILE));
    if (!trayImage) {
        trayImage = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_SPEAKER_BALANCE),
                                                 IMAGE_ICON, iconWidth, iconHeight, 0));
    }
    g_speaker.data.hIcon = trayImage ? trayImage : LoadIconW(nullptr, IDI_APPLICATION);
    AudioMonitor::SetUnmutePrompts(g_settings.tray.unmutePrompts);
    AudioMonitor::SetAllMicrophones(g_settings.tray.allMicrophones);
    AudioMonitor::SetAutoMute(g_settings.tray.autoMute);
    if (!AudioMonitor::Start(hwnd)) {
        RefreshAudioEndpoint(hwnd);
        Warn(L"Audio notifications unavailable", L"The microphone mute lock is unavailable. Restart Audio Balance Lock to resume monitoring audio changes.", TRUE);
    }
    const bool iconVisible = ApplyTrayIcons(g_settings.tray.icons);
    const auto& tray = g_settings.tray;
    if (tray.muteKey) {
        if (ValidMuteShortcut(tray.muteModifiers, tray.muteKey) &&
            RegisterHotKey(hwnd, 1, tray.muteModifiers | MOD_NOREPEAT, tray.muteKey))
            g_muteHotkeyId = 1;
        else
            Warn(L"Mute shortcut unavailable", L"Choose another shortcut in Settings.");
    }
    if (!iconVisible && !startedWithWindows) {
        PostMessageW(hwnd, kOpenMenuMessage, 0, 0);
    }

    runApp();
    TrayWheel::Stop();
    BalanceSave::Flush(hwnd);
    if (g_muteHotkeyId) UnregisterHotKey(hwnd, g_muteHotkeyId);
    if (g_foregroundHook) UnhookWinEvent(g_foregroundHook);
    AudioMonitor::Stop();
    MuteGlow::Hide();
    UnregisterClassW(MuteGlow::ClassName, g_nativeModule);
    EndBalanceEdit();
    g_speaker.SetVisible(false);
    g_microphone.SetVisible(false);
    if (g_microphone.data.hIcon) DestroyIcon(g_microphone.data.hIcon);
    KillTimer(hwnd, kSessionRetry);
    WindowBalance::Stop();
    CleanupAudio();
    g_deviceEnumerator.reset();
    if (trayImage) DestroyIcon(trayImage);
    DestroyWindow(hwnd);
    CoUninitialize();
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) g_nativeModule = instance;
    return TRUE;
}
