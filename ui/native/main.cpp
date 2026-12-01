#include <windows.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <shellapi.h>
#include <commctrl.h>
#include <algorithm>
#include <ksmedia.h>
#include <functiondiscoverykeys_devpkey.h>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <io.h>
#include <new>
#include <memory>
#include <string>
#include <vector>

#include "../../app-resource.h"

#ifdef _MSC_VER
#pragma comment(lib, "Ole32.lib")
#pragma comment(lib, "Shell32.lib")
#pragma comment(lib, "Comctl32.lib")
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
bool g_menuOpen = false;
#ifndef BALANCE_XAML
constexpr UINT_PTR kNoticeTimer = 1;
HWND g_noticeWindow = nullptr;
#endif
constexpr int kBalanceSlider = 10;
constexpr int kBalanceLabel = 11;
constexpr int kDevicePicker = 12;

#ifdef BALANCE_XAML
using ShowBalanceCallback = void (*)(HWND, LONG, LONG);
using ShowNoticeCallback = void (*)(HWND);
using AppCallback = void (*)();
ShowBalanceCallback g_showBalancePopup = nullptr;
ShowNoticeCallback g_showRestoreNotice = nullptr;
AppCallback g_shutdownApp = nullptr;
HINSTANCE g_nativeModule = nullptr;
#endif

struct OutputDevice {
    std::wstring id;
    std::wstring name;
};

std::vector<OutputDevice> g_balanceDevices;
HWND g_balanceWindow = nullptr;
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
                bool showTrayIcon, bool notifyOnRestore, int rearBalance, int fade) {
    const auto path = ConfigPath();
    if (path.empty()) return false;
    wchar_t temporary[MAX_PATH]{};
    if (!GetTempFileNameW(path.parent_path().c_str(), L"abl", 0, temporary)) return false;

    FILE* file = _wfopen(temporary, L"w");
    bool saved = false;
    if (file) {
        saved = fwprintf(file, L"%ls %f %f %d %d %d %d\n", deviceId.c_str(), left, right,
                         showTrayIcon ? 1 : 0, notifyOnRestore ? 1 : 0, rearBalance, fade) >= 0
             && fflush(file) == 0 && _commit(_fileno(file)) == 0;
        if (fclose(file) != 0) saved = false;
    }
    if (saved && MoveFileExW(temporary, path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temporary);
    return false;
}

bool SaveTrayPreferences(bool showTrayIcon, bool notifyOnRestore) {
    return SaveConfig(g_savedDeviceId, g_savedLeft, g_savedRight, showTrayIcon, notifyOnRestore,
                      g_savedRearBalance, g_savedFade);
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

bool PopulateDevicePicker(HWND picker) {
    const int selected = LoadBalanceDevices();
    for (const auto& device : g_balanceDevices) {
        if (SendMessageW(picker, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(device.name.c_str())) < 0)
            return false;
    }
    return SendMessageW(picker, CB_SETCURSEL, selected, 0) != CB_ERR;
}

void UpdateBalanceLabel(HWND window) {
    const int position = static_cast<int>(SendDlgItemMessageW(window, kBalanceSlider, TBM_GETPOS, 0, 0));
    const std::wstring label = position == 0 ? L"Center"
        : (position < 0 ? L"Left " : L"Right ") + std::to_wstring(std::abs(position)) + L"%";
    SetDlgItemTextW(window, kBalanceLabel, label.c_str());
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

const OutputDevice* SelectedOutput(HWND window) {
    return OutputAt(static_cast<int>(SendDlgItemMessageW(window, kDevicePicker, CB_GETCURSEL, 0, 0)));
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
    if (!applied || !SaveConfig(deviceId, left, right, g_showTrayIcon, g_notifyOnRestore, rearBalance, fade)) {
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
    return CommitResult::Success;
}

int SliderPosition(HWND window) {
    return static_cast<int>(SendDlgItemMessageW(window, kBalanceSlider, TBM_GETPOS, 0, 0));
}

LRESULT CALLBACK BalanceWndProc(HWND window, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_HSCROLL && reinterpret_cast<HWND>(lParam) == GetDlgItem(window, kBalanceSlider)) {
        UpdateBalanceLabel(window);
        PreviewBalance(SelectedOutput(window), SliderPosition(window), kNoRearBalance, 0);
        return 0;
    }
    if (msg == DM_GETDEFID) return MAKELRESULT(IDOK, DC_HASDEFID);
    if (msg == WM_COMMAND) {
        switch (LOWORD(wParam)) {
        case kDevicePicker:
            if (HIWORD(wParam) == CBN_SELCHANGE) {
                int position = 0;
                int rearBalance = kNoRearBalance;
                int fade = 0;
                if (ReadOutputBalance(SelectedOutput(window), position, rearBalance, fade)) {
                    SendDlgItemMessageW(window, kBalanceSlider, TBM_SETPOS, TRUE, position);
                    UpdateBalanceLabel(window);
                }
            }
            return 0;
        case IDOK: {
            const auto result = CommitBalance(GetWindow(window, GW_OWNER), SelectedOutput(window),
                                              SliderPosition(window), kNoRearBalance, 0);
            if (result != CommitResult::Success) {
                MessageBoxW(window, result == CommitResult::SaveFailed
                    ? L"Could not save the balance settings. Check write access to the app folder."
                    : L"The output device could not be updated. Check that it is still connected.",
                            L"Set Balance", MB_OK | MB_ICONWARNING);
                return 0;
            }
            DestroyWindow(window);
            return 0;
        }
        case IDCANCEL:
            DestroyWindow(window);
            return 0;
        }
    }
    if (msg == WM_NCDESTROY && window == g_balanceWindow) {
        EndBalancePreview(true);
        g_balanceWindow = nullptr;
        g_balanceDevices.clear();
    }
    return DefWindowProcW(window, msg, wParam, lParam);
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

#ifdef BALANCE_XAML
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
#endif

void ShowBalanceWindow(HWND owner, POINT anchor) {
#ifdef BALANCE_XAML
    g_showBalancePopup(owner, anchor.x, anchor.y);
    return;
#endif
    if (g_balanceWindow) {
        SetForegroundWindow(g_balanceWindow);
        return;
    }

    const HINSTANCE instance = GetModuleHandleW(nullptr);
    const INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_BAR_CLASSES};
    if (!InitCommonControlsEx(&controls)) return;
    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = BalanceWndProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_AUDIO_BALANCE));
    windowClass.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    windowClass.lpszClassName = L"AudioBalanceSlider";
    if (!RegisterClassW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;

    constexpr DWORD style = WS_CAPTION | WS_SYSMENU | WS_POPUP;
    RECT size{0, 0, 370, 222};
    AdjustWindowRectEx(&size, style, FALSE, WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT);
    const LONG width = size.right - size.left;
    const LONG height = size.bottom - size.top;
    const POINT positionOnScreen = BalancePopupPosition(anchor, width, height);
    HWND window = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT,
                                  windowClass.lpszClassName, L"Set Balance", style,
                                  positionOnScreen.x, positionOnScreen.y, width, height,
                                  owner, nullptr, instance, nullptr);
    if (!window) return;
    g_balanceWindow = window;

    const auto addControl = [&](const wchar_t* type, const wchar_t* text, DWORD flags,
                                int x, int y, int width, int height, int id) {
        HWND control = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | flags,
                                      x, y, width, height, window,
                                      reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
        if (control) {
            SendMessageW(control, WM_SETFONT,
                         reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        }
        return control;
    };

    addControl(L"STATIC", L"&Output device", WS_GROUP | SS_LEFT, 18, 16, 334, 19, 0);
    HWND picker = addControl(WC_COMBOBOXW, L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
                             18, 39, 334, 180, kDevicePicker);
    addControl(L"STATIC", L"Left", SS_LEFT, 18, 83, 54, 19, 0);
    addControl(L"STATIC", L"Center", SS_CENTER, 133, 83, 104, 19, 0);
    addControl(L"STATIC", L"Right", SS_RIGHT, 298, 83, 54, 19, 0);
    HWND slider = addControl(TRACKBAR_CLASSW, L"", WS_TABSTOP | TBS_AUTOTICKS,
                             15, 104, 340, 38, kBalanceSlider);
    HWND label = addControl(L"STATIC", L"", SS_CENTER, 18, 148, 334, 20, kBalanceLabel);
    HWND apply = addControl(L"BUTTON", L"Apply", WS_TABSTOP | BS_DEFPUSHBUTTON,
                            170, 183, 86, 29, IDOK);
    HWND cancel = addControl(L"BUTTON", L"Cancel", WS_TABSTOP | BS_PUSHBUTTON,
                             266, 183, 86, 29, IDCANCEL);
    if (!picker || !slider || !label || !apply || !cancel || !PopulateDevicePicker(picker)) {
        DestroyWindow(window);
        return;
    }

    const float peak = g_savedLeft > g_savedRight ? g_savedLeft : g_savedRight;
    const int position = peak > 0.0f
        ? static_cast<int>(std::lround(100.0f * (g_savedRight - g_savedLeft) / peak)) : 0;
    SendMessageW(slider, TBM_SETRANGEMIN, FALSE, -100);
    SendMessageW(slider, TBM_SETRANGEMAX, TRUE, 100);
    SendMessageW(slider, TBM_SETTICFREQ, 50, 0);
    SendMessageW(slider, TBM_SETPOS, TRUE, position);
    UpdateBalanceLabel(window);
    ShowWindow(window, SW_SHOW);
    SetForegroundWindow(window);
    SetFocus(slider);
}

bool SetTrayIconVisible(bool visible) {
    if (visible == g_iconAdded) return true;
    if (!Shell_NotifyIconW(visible ? NIM_ADD : NIM_DELETE, &g_trayIcon)) return false;
    g_iconAdded = visible;
    return true;
}

#ifndef BALANCE_XAML
LRESULT CALLBACK NoticeWndProc(HWND window, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_TIMER && wParam == kNoticeTimer) {
        DestroyWindow(window);
        return 0;
    }
    if (msg == WM_DESTROY) {
        KillTimer(window, kNoticeTimer);
        g_noticeWindow = nullptr;
        return 0;
    }
    return DefWindowProcW(window, msg, wParam, lParam);
}
#endif

void ShowRestoreNotice(HWND owner) {
#ifdef BALANCE_XAML
    if (g_showRestoreNotice) g_showRestoreNotice(owner);
#else
    if (g_noticeWindow) return;

    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = NoticeWndProc;
    windowClass.hInstance = instance;
    windowClass.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    windowClass.lpszClassName = L"AudioBalanceRestoreNotice";
    if (!RegisterClassW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;

    RECT workArea{};
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0)) return;
    constexpr int width = 294;
    constexpr int height = 86;
    HWND notice = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
                                  windowClass.lpszClassName, L"Audio Balance Lock",
                                  WS_POPUP | WS_BORDER, workArea.right - width - 16,
                                  workArea.bottom - height - 16, width, height,
                                  owner, nullptr, instance, nullptr);
    if (!notice) return;
    g_noticeWindow = notice;
    HWND text = CreateWindowExW(0, L"STATIC",
                                L"Audio Balance Lock\r\nRestored the saved left/right balance.",
                                WS_CHILD | WS_VISIBLE, 16, 18, width - 32, height - 24,
                                notice, nullptr, instance, nullptr);
    if (!text || !SetTimer(notice, kNoticeTimer, 3500, nullptr)) {
        DestroyWindow(notice);
        return;
    }
    SendMessageW(text, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    ShowWindow(notice, SW_SHOWNOACTIVATE);
#endif
}

void ShowTrayMenu(HWND hwnd) {
    if (g_balanceWindow) {
        SetForegroundWindow(g_balanceWindow);
        return;
    }
    if (g_menuOpen) return;

    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    const bool startAtSignIn = StartsAtSignIn();
    AppendMenuW(menu, MF_STRING, 1, L"Restore Balance");
    AppendMenuW(menu, MF_STRING, 2, L"Set Balance...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (g_showTrayIcon ? MF_CHECKED : MF_UNCHECKED), 5, L"Show tray icon");
    AppendMenuW(menu, MF_STRING | (g_notifyOnRestore ? MF_CHECKED : MF_UNCHECKED), 6,
                L"Notify when balance is restored");
    AppendMenuW(menu, MF_STRING | (startAtSignIn ? MF_CHECKED : MF_UNCHECKED), 7,
                L"Start at startup");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 4, L"Exit");

    POINT position{};
    GetCursorPos(&position);
    SetForegroundWindow(hwnd);
    g_menuOpen = true;
    const UINT selected = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                         position.x, position.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    switch (selected) {
    case 1:
        if (RestoreBalance() == BalanceResult::Failed)
            MessageBoxW(hwnd, L"The selected output is unavailable or could not be updated.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
        break;
    case 2:
        ShowBalanceWindow(hwnd, position);
        break;
    case 4:
#ifdef BALANCE_XAML
        g_shutdownApp();
#else
        PostQuitMessage(0);
#endif
        break;
    case 5:
        if (SetTrayIconVisible(!g_showTrayIcon)) {
            if (SaveTrayPreferences(!g_showTrayIcon, g_notifyOnRestore)) {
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
        if (SaveTrayPreferences(g_showTrayIcon, !g_notifyOnRestore))
            g_notifyOnRestore = !g_notifyOnRestore;
        else
            MessageBoxW(hwnd, L"Could not save the notification setting. Check write access to the app folder.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
        break;
    case 7:
        if (!SetStartAtSignIn(!startAtSignIn)) {
            MessageBoxW(hwnd, L"Windows could not update the startup setting.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
        }
        break;
    }
    g_menuOpen = false;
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

#ifdef BALANCE_XAML
BALANCE_EXPORT int RunBalanceTray(BOOL startedWithWindows, ShowBalanceCallback showBalance,
                                 AppCallback runApp, AppCallback shutdownApp,
                                 ShowNoticeCallback showNotice) {
    const HINSTANCE hInstance = g_nativeModule;
    g_showBalancePopup = showBalance;
    g_shutdownApp = shutdownApp;
    g_showRestoreNotice = showNotice;
#else
int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR commandLine, int) {
    const bool startedWithWindows = lstrcmpiA(commandLine, "--startup") == 0;
#endif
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
    if (f) {
        wchar_t devBuf[256]{};
        float left = 0.0f;
        float right = 0.0f;
        int showTrayIcon = 1;
        int notifyOnRestore = 1;
        int rearBalance = kNoRearBalance;
        int fade = 0;
        const int fields = fwscanf(f, L"%255ls %f %f %d %d %d %d", devBuf, &left, &right,
                                   &showTrayIcon, &notifyOnRestore, &rearBalance, &fade);
        if (fields >= 3
            && left >= 0.0f && left <= 1.0f && right >= 0.0f && right <= 1.0f) {
            g_savedDeviceId = devBuf;
            g_savedLeft = left;
            g_savedRight = right;
            if (fields >= 6 && rearBalance >= -100 && rearBalance <= 100) g_savedRearBalance = rearBalance;
            if (fields >= 7 && fade >= -100 && fade <= 100) g_savedFade = fade;
        }
        if (fields >= 4) g_showTrayIcon = showTrayIcon != 0;
        if (fields >= 5) g_notifyOnRestore = notifyOnRestore != 0;
        fclose(f);
    }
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

    int result = 0;
#ifdef BALANCE_XAML
    runApp();
    EndBalanceEdit();
#else
    MSG msg{};
    while ((result = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        if (!g_balanceWindow || !IsDialogMessageW(g_balanceWindow, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
#endif
    SetTrayIconVisible(false);
    KillTimer(hwnd, kAudioTimer);
    if (g_balanceWindow) DestroyWindow(g_balanceWindow);

    CleanupAudio();
    if (trayImage) DestroyIcon(trayImage);
    DestroyWindow(hwnd);
    CoUninitialize();
    return result < 0 ? 1 : 0;
}

#ifdef BALANCE_XAML
BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) g_nativeModule = instance;
    return TRUE;
}
#endif
