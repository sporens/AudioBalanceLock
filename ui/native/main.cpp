#include <windows.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <shellapi.h>
#include <algorithm>
#include <cerrno>
#include <ksmedia.h>
#include <functiondiscoverykeys_devpkey.h>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <io.h>
#include <new>
#include <memory>
#include <string>
#include <vector>

#include "../../app-resource.h"
#include "window_balance.h"

#ifdef _MSC_VER
#pragma comment(lib, "Ole32.lib")
#pragma comment(lib, "Shell32.lib")
#pragma comment(lib, "Advapi32.lib")
#endif

// Global State
std::wstring g_savedDeviceId = L"default";
float g_savedLeft = 1.0f;
float g_savedRight = 1.0f;
constexpr int kNoRearBalance = 101;
int g_savedRearBalance = kNoRearBalance;
int g_savedFade = 0;
int g_lockedRearChannel = -1;
IAudioEndpointVolume* g_pEndpointVolume = NULL;
IMMDevice* g_pCurrentDevice = nullptr;
constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kRestoreMessage = WM_APP + 2;
constexpr UINT kOpenMenuMessage = WM_APP + 3;
constexpr wchar_t kTrayWindowClass[] = L"AudioBalanceTray";
constexpr wchar_t kStartupKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kStartupEntry[] = L"AudioBalanceLock";
constexpr UINT_PTR kAudioTimer = 2;
NOTIFYICONDATAW g_trayIcon{};
UINT g_taskbarCreated = 0;
bool g_iconAdded = false;
bool g_showTrayIcon = true;
bool g_notifyOnRestore = true;
bool g_panWindows = false;
constexpr int kDefaultWindowPanStrength = 75;
int g_windowPanStrength = kDefaultWindowPanStrength;

using ShowPopupCallback = void (*)(HWND, LONG, LONG);
using ShowNoticeCallback = void (*)(HWND);
using AppCallback = void (*)();
ShowPopupCallback g_showBalancePopup = nullptr;
ShowPopupCallback g_showTrayPopup = nullptr;
ShowNoticeCallback g_showRestoreNotice = nullptr;
WindowBalance::MoveNotice g_showMoveNotice = nullptr;
AppCallback g_shutdownApp = nullptr;
HINSTANCE g_nativeModule = nullptr;

struct OutputDevice {
    std::wstring id;
    std::wstring name;
};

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
    PROPVARIANT speakers;
    PropVariantInit(&speakers);
    constexpr PROPERTYKEY physicalSpeakers = {
        {0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}}, 3
    };
    const HRESULT result = properties->GetValue(physicalSpeakers, &speakers);
    const DWORD mask = SUCCEEDED(result) && speakers.vt == VT_UI4 ? speakers.ulVal : 0;
    PropVariantClear(&speakers);
    properties->Release();

    constexpr DWORD required = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT
                             | SPEAKER_BACK_LEFT | SPEAKER_BACK_RIGHT;
    if ((mask & required) != required) return -1;

    UINT mapped = 0;
    int rear = 0;
    for (DWORD bit = 1; bit; bit <<= 1) {
        if (!(mask & bit)) continue;
        ++mapped;
        if (bit < SPEAKER_BACK_LEFT) ++rear;
    }
    return mapped == channels ? rear : -1;
}

BalanceResult ApplyBalanceRatio(IAudioEndpointVolume* volume, float left, float right,
                                int rearChannel = -1, int rearBalance = kNoRearBalance, int fade = 0) {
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

BalanceResult RestoreBalance() {
    return ApplyBalanceRatio(g_pEndpointVolume, g_savedLeft, g_savedRight,
                             g_lockedRearChannel, g_savedRearBalance, g_savedFade);
}

class VolumeCallback final : public IAudioEndpointVolumeCallback {
    LONG refCount = 1;
    LONG pending = 0;
    HWND window;
    UINT_PTR generation;

public:
    VolumeCallback(HWND hwnd, UINT_PTR generation) : window(hwnd), generation(generation) {}

    bool Consume(WPARAM messageGeneration) {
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

HRESULT CreateDeviceEnumerator(IMMDeviceEnumerator** enumerator) {
    return CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                            __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(enumerator));
}

void CleanupAudio() {
    g_lockedRearChannel = -1;
    if (g_callback) {
        g_pEndpointVolume->UnregisterControlChangeNotify(g_callback);
        g_callback->Release();
        g_callback = nullptr;
    }
    if (g_pEndpointVolume) {
        g_pEndpointVolume->Release();
        g_pEndpointVolume = nullptr;
    }
    if (g_pCurrentDevice) {
        g_pCurrentDevice->Release();
        g_pCurrentDevice = nullptr;
    }
}

bool CanSetBalance(IAudioEndpointVolume* volume) {
    UINT channels = 0;
    return volume && SUCCEEDED(volume->GetChannelCount(&channels)) && channels >= 2;
}

IMMDevice* FindActiveEndpoint(const std::wstring& deviceId) {
    IMMDeviceEnumerator* enumerator = nullptr;
    if (FAILED(CreateDeviceEnumerator(&enumerator))) return nullptr;

    IMMDevice* device = nullptr;
    const HRESULT found = (deviceId.empty() || deviceId == L"default")
        ? enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)
        : enumerator->GetDevice(deviceId.c_str(), &device);
    enumerator->Release();
    if (FAILED(found)) return nullptr;
    DWORD state = 0;
    if (FAILED(device->GetState(&state)) || state != DEVICE_STATE_ACTIVE) {
        device->Release();
        return nullptr;
    }
    return device;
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

bool OpenAudioEndpoint(const std::wstring& deviceId, IMMDevice** endpoint,
                       IAudioEndpointVolume** volume) {
    IMMDevice* device = FindActiveEndpoint(deviceId);
    if (!device) return false;
    const HRESULT activated = device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                                reinterpret_cast<void**>(volume));
    if (FAILED(activated)) {
        device->Release();
        return false;
    }

    *endpoint = device;
    return true;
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
    g_pCurrentDevice = device;
    g_pEndpointVolume = volume;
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

bool SaveConfig(const std::wstring& deviceId, float left, float right,
                bool showTrayIcon, bool notifyOnRestore, int rearBalance, int fade, bool panWindows) {
    const auto path = ConfigPath();
    if (path.empty()) return false;
    wchar_t temporary[MAX_PATH]{};
    if (!GetTempFileNameW(path.parent_path().c_str(), L"abl", 0, temporary)) return false;

    FILE* file = _wfopen(temporary, L"w");
    bool saved = false;
    if (file) {
        saved = fwprintf(file, L"%ls %f %f %d %d %d %d %d\nwindowPanStrength=%d\n", deviceId.c_str(), left, right,
                         showTrayIcon ? 1 : 0, notifyOnRestore ? 1 : 0, rearBalance, fade, panWindows ? 1 : 0,
                         g_windowPanStrength) >= 0
             && fflush(file) == 0 && _commit(_fileno(file)) == 0;
        if (fclose(file) != 0) saved = false;
    }
    if (saved && MoveFileExW(temporary, path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temporary);
    return false;
}

bool SaveTrayPreferences(bool showTrayIcon, bool notifyOnRestore, bool panWindows) {
    return SaveConfig(g_savedDeviceId, g_savedLeft, g_savedRight, showTrayIcon, notifyOnRestore,
                      g_savedRearBalance, g_savedFade, panWindows);
}

std::vector<OutputDevice> GetOutputDevices() {
    std::vector<OutputDevice> outputs{{L"default", L"Windows default output"}};
    IMMDeviceEnumerator* enumerator = nullptr;
    if (FAILED(CreateDeviceEnumerator(&enumerator))) return outputs;

    IMMDeviceCollection* devices = nullptr;
    const HRESULT result = enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &devices);
    enumerator->Release();
    if (FAILED(result)) return outputs;

    UINT count = 0;
    if (SUCCEEDED(devices->GetCount(&count))) {
        for (UINT i = 0; i < count; ++i) {
            IMMDevice* device = nullptr;
            if (FAILED(devices->Item(i, &device))) continue;

            LPWSTR id = nullptr;
            if (SUCCEEDED(device->GetId(&id))) {
                IPropertyStore* properties = nullptr;
                PROPVARIANT name;
                PropVariantInit(&name);
                if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &properties))) {
                    properties->GetValue(PKEY_Device_FriendlyName, &name);
                    properties->Release();
                }
                outputs.push_back({id, name.vt == VT_LPWSTR && name.pwszVal
                    ? name.pwszVal : L"Audio output " + std::to_wstring(i + 1)});
                PropVariantClear(&name);
                CoTaskMemFree(id);
            }
            device->Release();
        }
    }
    devices->Release();
    return outputs;
}

int LoadBalanceDevices() {
    g_balanceDevices = GetOutputDevices();
    const auto current = std::find_if(g_balanceDevices.begin(), g_balanceDevices.end(),
        [](const OutputDevice& device) { return device.id == g_savedDeviceId; });
    if (current == g_balanceDevices.end()) {
        g_balanceDevices.push_back({g_savedDeviceId, L"Previously selected output (unavailable)"});
        return static_cast<int>(g_balanceDevices.size() - 1);
    }
    return static_cast<int>(current - g_balanceDevices.begin());
}

struct BalancePreview {
    IMMDevice* endpoint = nullptr;
    IAudioEndpointVolume* volume = nullptr;
    float originalLeft = 0.0f;
    float originalRight = 0.0f;
    bool targetsLockedDevice = false;
    bool adjusting = false;
    float previewLeft = 1.0f;
    float previewRight = 1.0f;
    int rearChannel = -1;
    float originalRearLeft = 0.0f;
    float originalRearRight = 0.0f;
    float originalMaster = 0.0f;
    int rearBalance = kNoRearBalance;
    int fade = 0;
};

BalancePreview g_preview;

BalanceResult ApplyPreviewBalance() {
    return ApplyBalanceRatio(g_preview.volume, g_preview.previewLeft, g_preview.previewRight,
                             g_preview.rearChannel, g_preview.rearBalance, g_preview.fade);
}

void RefreshAudioEndpoint(HWND owner) {
    IMMDevice* device = FindActiveEndpoint(g_savedDeviceId);
    if (g_panWindows) WindowBalance::Refresh(device);
    if (SameEndpoint(device, g_pCurrentDevice)) {
        device->Release();
        return;
    }

    CleanupAudio();
    g_preview.targetsLockedDevice = false;
    if (!device) return;

    IAudioEndpointVolume* volume = nullptr;
    if (SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                   reinterpret_cast<void**>(&volume)))) {
        if (CanSetBalance(volume)) {
            if (auto* callback = RegisterVolumeCallback(owner, volume)) {
                AdoptAudioEndpoint(device, volume, callback);
                g_preview.targetsLockedDevice = SameEndpoint(g_preview.endpoint, device);
                const auto result = g_preview.targetsLockedDevice && g_preview.adjusting
                    ? ApplyPreviewBalance()
                    : RestoreBalance();
                if (result == BalanceResult::Failed) {
                    CleanupAudio();
                    g_preview.targetsLockedDevice = false;
                }
            }
        }
        volume->Release();
    }
    device->Release();
}

void EndBalancePreview(bool restore) {
    if (!g_preview.volume) return;
    if (restore && g_preview.adjusting) {
        float master = 0.0f;
        if (g_preview.rearChannel >= 0 && g_preview.originalMaster > 0.0f &&
            SUCCEEDED(g_preview.volume->GetMasterVolumeLevelScalar(&master))) {
            const float scale = master / g_preview.originalMaster;
            const auto level = [scale](float value) { return std::clamp(value * scale, 0.0f, 1.0f); };
            SetBalanceLevels(g_preview.volume, level(g_preview.originalLeft), level(g_preview.originalRight));
            SetBalanceLevels(g_preview.volume, level(g_preview.originalRearLeft),
                             level(g_preview.originalRearRight), g_preview.rearChannel);
        } else if (g_preview.targetsLockedDevice && g_savedRearBalance != kNoRearBalance) {
            RestoreBalance();
        } else {
            ApplyBalanceRatio(g_preview.volume, g_preview.originalLeft, g_preview.originalRight);
        }
    }
    g_preview.volume->Release();
    g_preview.endpoint->Release();
    g_preview = {};
}

const OutputDevice* OutputAt(int selected) {
    return selected >= 0 && static_cast<size_t>(selected) < g_balanceDevices.size()
        ? &g_balanceDevices[static_cast<size_t>(selected)] : nullptr;
}

bool PrepareBalancePreview(const OutputDevice& device) {
    if (g_preview.volume) return true;
    if (!OpenAudioEndpoint(device.id, &g_preview.endpoint, &g_preview.volume)) return false;
    if (!CanSetBalance(g_preview.volume)
        || FAILED(g_preview.volume->GetChannelVolumeLevelScalar(0, &g_preview.originalLeft))
        || FAILED(g_preview.volume->GetChannelVolumeLevelScalar(1, &g_preview.originalRight))) {
        EndBalancePreview(false);
        return false;
    }

    g_preview.targetsLockedDevice = SameEndpoint(g_preview.endpoint, g_pCurrentDevice);
    g_preview.rearChannel = FindRearPair(g_preview.endpoint, g_preview.volume);
    if (g_preview.rearChannel >= 0 &&
        (FAILED(g_preview.volume->GetChannelVolumeLevelScalar(g_preview.rearChannel, &g_preview.originalRearLeft))
        || FAILED(g_preview.volume->GetChannelVolumeLevelScalar(g_preview.rearChannel + 1, &g_preview.originalRearRight))
        || FAILED(g_preview.volume->GetMasterVolumeLevelScalar(&g_preview.originalMaster)))) {
        g_preview.rearChannel = -1;
    }
    if (g_preview.targetsLockedDevice && g_preview.originalLeft == 0.0f
                                      && g_preview.originalRight == 0.0f) {
        g_preview.originalLeft = g_savedLeft;
        g_preview.originalRight = g_savedRight;
    }
    return true;
}

void PreviewBalance(const OutputDevice* device, int position, int rearBalance, int fade) {
    if (!device || !PrepareBalancePreview(*device)) return;
    SliderRatio(position, g_preview.previewLeft, g_preview.previewRight);
    g_preview.rearBalance = rearBalance;
    g_preview.fade = fade;
    g_preview.adjusting = true;
    ApplyPreviewBalance();
}

int BalancePosition(float left, float right) {
    const float peak = (std::max)(left, right);
    return peak > 0.0f ? static_cast<int>(std::lround(100.0f * (right - left) / peak)) : 0;
}

bool ReadOutputBalance(const OutputDevice* device, int& position, int& rearBalance, int& fade) {
    EndBalancePreview(true);
    rearBalance = kNoRearBalance;
    fade = 0;
    if (!device || !PrepareBalancePreview(*device)) return false;
    position = g_preview.targetsLockedDevice ? BalancePosition(g_savedLeft, g_savedRight)
        : BalancePosition(g_preview.originalLeft, g_preview.originalRight);
    if (g_preview.rearChannel >= 0) {
        if (g_preview.targetsLockedDevice && g_savedRearBalance != kNoRearBalance) {
            rearBalance = g_savedRearBalance;
            fade = g_savedFade;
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

enum class CommitResult { Success, DeviceUnavailable, SaveFailed };

CommitResult CommitBalance(HWND owner, const OutputDevice* device, int position, int rearBalance, int fade) {
    if (!device || !PrepareBalancePreview(*device))
        return CommitResult::DeviceUnavailable;

    // The selected device can disappear or change while the popup is open.
    IMMDevice* current = FindActiveEndpoint(device->id);
    const bool same = SameEndpoint(current, g_preview.endpoint);
    const bool supportsRear = rearBalance == kNoRearBalance || (same && g_preview.rearChannel >= 0
        && FindRearPair(current, g_preview.volume) == g_preview.rearChannel);
    if (current) current->Release();
    if (!same || !supportsRear) {
        EndBalancePreview(true);
        return CommitResult::DeviceUnavailable;
    }

    std::wstring deviceId = device->id;
    auto* callback = RegisterVolumeCallback(owner, g_preview.volume);
    if (!callback) return CommitResult::DeviceUnavailable;

    float left, right;
    SliderRatio(position, left, right);
    const bool applied = ApplyBalanceRatio(g_preview.volume, left, right, g_preview.rearChannel,
                                          rearBalance, fade) != BalanceResult::Failed;
    if (!applied || !SaveConfig(deviceId, left, right, g_showTrayIcon, g_notifyOnRestore,
                                rearBalance, fade, g_panWindows)) {
        g_preview.volume->UnregisterControlChangeNotify(callback);
        callback->Release();
        g_preview.adjusting = true;
        EndBalancePreview(true);
        return applied ? CommitResult::SaveFailed : CommitResult::DeviceUnavailable;
    }

    AdoptAudioEndpoint(g_preview.endpoint, g_preview.volume, callback);
    g_savedDeviceId.swap(deviceId);
    g_savedLeft = left;
    g_savedRight = right;
    g_savedRearBalance = rearBalance;
    g_savedFade = fade;
    EndBalancePreview(false);
    if (g_panWindows) WindowBalance::Refresh(g_pCurrentDevice);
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
    if (!g_iconAdded) return FALSE;
    NOTIFYICONIDENTIFIER icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = g_trayIcon.hWnd;
    icon.uID = g_trayIcon.uID;
    RECT bounds{};
    return SUCCEEDED(Shell_NotifyIconGetRect(&icon, &bounds)) && PtInRect(&bounds, {x, y});
}
BALANCE_EXPORT void PositionBalancePopup(HWND window, LONG x, LONG y) {
    RECT bounds{};
    if (GetWindowRect(window, &bounds)) {
        const POINT position = BalancePopupPosition({x, y}, bounds.right - bounds.left, bounds.bottom - bounds.top);
        SetWindowPos(window, nullptr, position.x, position.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

void ShowBalanceWindow(HWND owner, POINT anchor) {
    g_showBalancePopup(owner, anchor.x, anchor.y);
}

bool SetTrayIconVisible(bool visible) {
    if (visible == g_iconAdded) return true;
    if (!Shell_NotifyIconW(visible ? NIM_ADD : NIM_DELETE, &g_trayIcon)) return false;
    g_iconAdded = visible;
    return true;
}


void ShowRestoreNotice(HWND owner) {
    if (g_showRestoreNotice) g_showRestoreNotice(owner);
}

void ShowTrayMenu(HWND hwnd) {
    POINT position{};
    if (GetCursorPos(&position)) g_showTrayPopup(hwnd, position.x, position.y);
}

BALANCE_EXPORT UINT GetTrayOptions() {
    return (g_showTrayIcon ? 1u : 0u) | (g_notifyOnRestore ? 2u : 0u)
        | (StartsAtSignIn() ? 4u : 0u) | (g_panWindows ? 8u : 0u);
}

BALANCE_EXPORT void ExecuteTrayCommand(HWND hwnd, UINT selected, LONG x, LONG y) {
    switch (selected) {
    case 1:
        if (RestoreBalance() == BalanceResult::Failed)
            MessageBoxW(hwnd, L"The selected output is unavailable or could not be updated.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
        break;
    case 2:
        ShowBalanceWindow(hwnd, {x, y});
        break;
    case 4:
        g_shutdownApp();
        break;
    case 5:
        if (SetTrayIconVisible(!g_showTrayIcon)) {
            if (SaveTrayPreferences(!g_showTrayIcon, g_notifyOnRestore, g_panWindows)) {
                g_showTrayIcon = !g_showTrayIcon;
            } else {
                SetTrayIconVisible(g_showTrayIcon);
                MessageBoxW(hwnd, L"Could not save the tray setting. Check write access to the app folder.",
                            L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
            }
        } else {
            MessageBoxW(hwnd, L"Windows could not update the tray icon.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
        }
        break;
    case 6:
        if (SaveTrayPreferences(g_showTrayIcon, !g_notifyOnRestore, g_panWindows))
            g_notifyOnRestore = !g_notifyOnRestore;
        else
            MessageBoxW(hwnd, L"Could not save the notification setting. Check write access to the app folder.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
        break;
    case 7:
        if (!SetStartAtSignIn(!StartsAtSignIn())) {
            MessageBoxW(hwnd, L"Windows could not update the startup setting.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
        }
        break;
    case 8: {
        const bool enable = !g_panWindows;
        if (enable && !WindowBalance::Start(hwnd, g_windowPanStrength, g_showMoveNotice)) {
            MessageBoxW(hwnd, L"Windows could not start tracking window positions.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
            break;
        }
        if (!SaveTrayPreferences(g_showTrayIcon, g_notifyOnRestore, enable)) {
            if (enable) WindowBalance::Stop();
            MessageBoxW(hwnd, L"Could not save the window balance setting. Check write access to the app folder.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
            break;
        }
        g_panWindows = enable;
        if (enable)
            RefreshAudioEndpoint(hwnd);
        else
            WindowBalance::Stop();
        break;
    }
    }
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == kOpenMenuMessage || (msg == kTrayMessage && lParam == WM_RBUTTONUP)) {
        ShowTrayMenu(hwnd);
        return 0;
    }
    if (msg == kTrayMessage && lParam == WM_LBUTTONUP) {
        POINT position{};
        if (GetCursorPos(&position)) ShowBalanceWindow(hwnd, position);
        return 0;
    }
    if (msg == kRestoreMessage) {
        if (!g_callback || !g_callback->Consume(wParam)) return 0;
        BalanceResult result;
        if (g_preview.adjusting && g_preview.targetsLockedDevice) {
            result = ApplyPreviewBalance();
        } else {
            result = RestoreBalance();
            if (result == BalanceResult::Changed && g_notifyOnRestore) ShowRestoreNotice(hwnd);
        }
        if (result == BalanceResult::Failed) {
            CleanupAudio();
            g_preview.targetsLockedDevice = false;
        }
        return 0;
    }
    if (msg == WM_DISPLAYCHANGE) WindowBalance::DisplayChanged();
    if (msg == WM_TIMER && wParam == WindowBalance::MoveTimer) {
        WindowBalance::UpdatePositions();
        return 0;
    }
    if (msg == WM_TIMER && wParam == kAudioTimer) {
        RefreshAudioEndpoint(hwnd);
        return 0;
    }
    if (g_taskbarCreated && msg == g_taskbarCreated) {
        g_iconAdded = false;
        if (g_showTrayIcon) SetTrayIconVisible(true);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

BALANCE_EXPORT int RunBalanceTray(BOOL startedWithWindows, ShowPopupCallback showBalance,
                                 AppCallback runApp, AppCallback shutdownApp,
                                 ShowNoticeCallback showNotice, ShowPopupCallback showMenu,
                                 WindowBalance::MoveNotice showMoveNotice) {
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

    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    FILE* f = _wfopen(ConfigPath().c_str(), L"r");
    bool saveDefaultPanStrength = !f && errno == ENOENT;
    if (f) {
        wchar_t devBuf[256]{};
        float left = 0.0f;
        float right = 0.0f;
        int showTrayIcon = 1;
        int notifyOnRestore = 1;
        int rearBalance = kNoRearBalance;
        int fade = 0;
        int panWindows = 0;
        const int fields = fwscanf(f, L"%255ls %f %f %d %d %d %d %d", devBuf, &left, &right,
                                   &showTrayIcon, &notifyOnRestore, &rearBalance, &fade, &panWindows);
        const bool validBalance = fields >= 3
            && left >= 0.0f && left <= 1.0f && right >= 0.0f && right <= 1.0f;
        if (validBalance) {
            g_savedDeviceId = devBuf;
            g_savedLeft = left;
            g_savedRight = right;
            if (fields >= 6 && rearBalance >= -100 && rearBalance <= 100) g_savedRearBalance = rearBalance;
            if (fields >= 7 && fade >= -100 && fade <= 100) g_savedFade = fade;
        }
        if (fields >= 4) g_showTrayIcon = showTrayIcon != 0;
        if (fields >= 5) g_notifyOnRestore = notifyOnRestore != 0;
        if (fields >= 8) g_panWindows = panWindows == 1;
        saveDefaultPanStrength = validBalance;
        wchar_t strength[64]{};
        if (fwscanf(f, L" windowPanStrength=%63ls", strength) == 1) {
            wchar_t* end = nullptr;
            const long value = std::wcstol(strength, &end, 10);
            if (end != strength && *end == L'\0' && value >= 0 && value <= 100) {
                g_windowPanStrength = static_cast<int>(value);
                saveDefaultPanStrength = false;
            }
        }
        fclose(f);
    }
    if (saveDefaultPanStrength) SaveTrayPreferences(g_showTrayIcon, g_notifyOnRestore, g_panWindows);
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
    if (g_panWindows && !WindowBalance::Start(hwnd, g_windowPanStrength, g_showMoveNotice)) {
        g_panWindows = false;
        MessageBoxW(hwnd, L"Windows could not start tracking window positions.",
                    L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
    }
    RefreshAudioEndpoint(hwnd);
    SetTimer(hwnd, kAudioTimer, 3000, nullptr);

    g_trayIcon.cbSize = sizeof(g_trayIcon);
    g_trayIcon.hWnd = hwnd;
    g_trayIcon.uID = 1;
    g_trayIcon.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_trayIcon.uCallbackMessage = kTrayMessage;
    const auto iconPath = ConfigPath().parent_path() / L"app.ico";
    const int iconWidth = GetSystemMetrics(SM_CXSMICON);
    const int iconHeight = GetSystemMetrics(SM_CYSMICON);
    HICON trayImage = static_cast<HICON>(LoadImageW(nullptr, iconPath.c_str(), IMAGE_ICON,
                                                   iconWidth, iconHeight, LR_LOADFROMFILE));
    if (!trayImage) {
        trayImage = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_AUDIO_BALANCE),
                                                 IMAGE_ICON, iconWidth, iconHeight, 0));
    }
    g_trayIcon.hIcon = trayImage ? trayImage : LoadIconW(nullptr, IDI_APPLICATION);
    lstrcpyW(g_trayIcon.szTip, L"Audio Balance Lock");
    const bool iconVisible = g_showTrayIcon && SetTrayIconVisible(true);
    if (!iconVisible && !startedWithWindows) {
        PostMessageW(hwnd, kOpenMenuMessage, 0, 0);
    }

    runApp();
    EndBalanceEdit();
    SetTrayIconVisible(false);
    KillTimer(hwnd, kAudioTimer);
    WindowBalance::Stop();
    CleanupAudio();
    if (trayImage) DestroyIcon(trayImage);
    DestroyWindow(hwnd);
    CoUninitialize();
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) g_nativeModule = instance;
    return TRUE;
}
