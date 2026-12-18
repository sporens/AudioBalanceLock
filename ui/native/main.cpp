#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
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
#include "settings.h"
#include "window_balance.h"

#ifdef _MSC_VER
#pragma comment(lib, "Ole32.lib")
#pragma comment(lib, "Shell32.lib")
#pragma comment(lib, "Advapi32.lib")
#pragma comment(lib, "Comctl32.lib")
#endif

// Settings and audio state are owned by the tray thread.
Settings g_settings;

int g_lockedRearChannel = -1;
IAudioEndpointVolume* g_endpointVolume = nullptr;
IMMDevice* g_currentDevice = nullptr;
ComPtr<IMMDeviceEnumerator> g_deviceEnumerator;
constexpr UINT kMicMessage = WM_APP + 4;
constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kRestoreMessage = WM_APP + 2;
constexpr UINT kOpenMenuMessage = WM_APP + 3;
constexpr wchar_t kTrayWindowClass[] = L"AudioBalanceTray";
constexpr wchar_t kStartupKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kStartupEntry[] = L"AudioBalanceLock";
NOTIFYICONDATAW g_trayIcon{};
NOTIFYICONDATAW g_micIcon{};
bool g_micAdded = false;
bool g_micUsesVersion4 = false;
bool g_menuFromMic = false;
Capture g_capture = Capture::Unknown;
int g_micState = -1;
bool g_micDecorated = false;
UINT g_taskbarCreated = 0;
bool g_iconAdded = false;
bool g_trayUsesVersion4 = false;

using ShowPopupCallback = void (*)(HWND, LONG, LONG);
using ShowNoticeCallback = void (*)(HWND);
using AppCallback = void (*)();
ShowPopupCallback g_showBalancePopup = nullptr;
ShowPopupCallback g_showTrayPopup = nullptr;
ShowNoticeCallback g_showRestoreNotice = nullptr;
WindowBalance::MoveNotice g_showMoveNotice = nullptr;
AppCallback g_micChanged = nullptr;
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

BalanceResult RestoreBalance() {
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

ComPtr<IMMDevice> DefaultMic() {
    auto* devices = DeviceEnumerator();
    if (!devices) return {};

    IMMDevice* device = nullptr;
    // eMultimedia is the default microphone used by the Windows Sound settings.
    const HRESULT found = devices->GetDefaultAudioEndpoint(eCapture, eMultimedia, &device);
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

ComPtr<IAudioEndpointVolume> FindMicVolume() {
    auto mic = DefaultMic();
    return mic ? OpenEndpointVolume(*mic) : ComPtr<IAudioEndpointVolume>{};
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

std::vector<OutputDevice> GetOutputDevices() {
    std::vector<OutputDevice> outputs{{L"default", L"Windows default output"}};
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

        PROPVARIANT name;
        PropVariantInit(&name);
        IPropertyStore* properties = nullptr;
        if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &properties))) {
            const ComPtr<IPropertyStore> store(properties);
            store->GetValue(PKEY_Device_FriendlyName, &name);
        }
        outputs.push_back({id.get(), name.vt == VT_LPWSTR && name.pwszVal
            ? name.pwszVal : L"Audio output " + std::to_wstring(i + 1)});
        PropVariantClear(&name);
    }
    return outputs;
}

int LoadBalanceDevices() {
    g_balanceDevices = GetOutputDevices();
    const auto current = std::find_if(g_balanceDevices.begin(), g_balanceDevices.end(),
        [](const OutputDevice& device) { return device.id == g_settings.output.deviceId; });
    if (current == g_balanceDevices.end()) {
        g_balanceDevices.push_back({g_settings.output.deviceId, L"Previously selected output (unavailable)"});
        return static_cast<int>(g_balanceDevices.size() - 1);
    }
    return static_cast<int>(current - g_balanceDevices.begin());
}

struct BalancePreview {
    // Retain the endpoint and its original levels until Apply, Cancel, or a device switch.
    ComPtr<IMMDevice> endpoint;
    ComPtr<IAudioEndpointVolume> volume;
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
    int rearBalance = NoRearBalance;
    int fade = 0;
};

BalancePreview g_preview;

BalanceResult ApplyPreviewBalance() {
    return ApplyBalanceRatio(g_preview.volume.get(), g_preview.previewLeft, g_preview.previewRight,
                             g_preview.rearChannel, g_preview.rearBalance, g_preview.fade);
}

void RefreshAudioEndpoint(HWND owner) {
    const auto device = FindActiveEndpoint(g_settings.output.deviceId);
    if (g_settings.tray.panWindows) WindowBalance::Refresh(device.get());
    if (SameEndpoint(device.get(), g_currentDevice) && CanSetBalance(g_endpointVolume)) return;

    CleanupAudio();
    g_preview.targetsLockedDevice = false;
    if (!device) return;

    const auto volume = OpenEndpointVolume(*device);
    if (!CanSetBalance(volume.get())) return;
    auto* callback = RegisterVolumeCallback(owner, volume.get());
    if (!callback) return;

    AdoptAudioEndpoint(device.get(), volume.get(), callback);
    g_preview.targetsLockedDevice = SameEndpoint(g_preview.endpoint.get(), device.get());
    const auto result = g_preview.targetsLockedDevice && g_preview.adjusting
        ? ApplyPreviewBalance()
        : RestoreBalance();
    if (result == BalanceResult::Failed) {
        CleanupAudio();
        g_preview.targetsLockedDevice = false;
    }
}

void EndBalancePreview(bool restore) {
    if (!g_preview.volume) return;
    if (restore && g_preview.adjusting) {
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
    g_preview.volume.reset();
    g_preview = {};
}

const OutputDevice* OutputAt(int selected) {
    return selected >= 0 && static_cast<size_t>(selected) < g_balanceDevices.size()
        ? &g_balanceDevices[static_cast<size_t>(selected)] : nullptr;
}

bool PrepareBalancePreview(const OutputDevice& device) {
    if (g_preview.volume) return true;
    auto endpoint = FindActiveEndpoint(device.id);
    if (!endpoint) return false;
    auto volume = OpenEndpointVolume(*endpoint);
    if (!volume) return false;
    g_preview.endpoint = std::move(endpoint);
    g_preview.volume = std::move(volume);
    if (!CanSetBalance(g_preview.volume.get())
        || FAILED(g_preview.volume->GetChannelVolumeLevelScalar(0, &g_preview.originalLeft))
        || FAILED(g_preview.volume->GetChannelVolumeLevelScalar(1, &g_preview.originalRight))) {
        EndBalancePreview(false);
        return false;
    }

    g_preview.targetsLockedDevice = SameEndpoint(g_preview.endpoint.get(), g_currentDevice);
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
    ApplyPreviewBalance();
}

int BalancePosition(float left, float right) {
    const float peak = (std::max)(left, right);
    return peak > 0.0f ? static_cast<int>(std::lround(100.0f * (right - left) / peak)) : 0;
}

bool ReadOutputBalance(const OutputDevice* device, int& position, int& rearBalance, int& fade) {
    EndBalancePreview(true);
    rearBalance = NoRearBalance;
    fade = 0;
    if (!device || !PrepareBalancePreview(*device)) return false;
    position = g_preview.targetsLockedDevice ? BalancePosition(g_settings.output.left, g_settings.output.right)
        : BalancePosition(g_preview.originalLeft, g_preview.originalRight);
    if (g_preview.rearChannel >= 0) {
        if (g_preview.targetsLockedDevice && g_settings.output.rearBalance != NoRearBalance) {
            rearBalance = g_settings.output.rearBalance;
            fade = g_settings.output.fade;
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
    ToggleIcon = 5,
    ToggleNotifications = 6,
    ToggleStartup = 7,
    ToggleWindowBalance = 8,
    ToggleMicMute = 9,
    ToggleMicRing = 10,
    ToggleAutoMute = 11,
    ToggleMicIcon = 12,
};

constexpr UINT kShowIconOption = 1;
constexpr UINT kNotifyOption = 2;
constexpr UINT kStartupOption = 4;
constexpr UINT kPanWindowsOption = 8;
constexpr UINT kMicRingOption = 16;
constexpr UINT kAutoMuteOption = 32;
constexpr UINT kShowMicIconOption = 64;

// Pin every value so a reordering here fails the build instead of the app.
static_assert(static_cast<int>(CommitResult::Success) == 0);
static_assert(static_cast<int>(CommitResult::DeviceUnavailable) == 1);
static_assert(static_cast<int>(CommitResult::SaveFailed) == 2);
static_assert(static_cast<unsigned>(TrayCommand::Restore) == 1);
static_assert(static_cast<unsigned>(TrayCommand::Configure) == 2);
static_assert(static_cast<unsigned>(TrayCommand::Exit) == 4);
static_assert(static_cast<unsigned>(TrayCommand::ToggleIcon) == 5);
static_assert(static_cast<unsigned>(TrayCommand::ToggleNotifications) == 6);
static_assert(static_cast<unsigned>(TrayCommand::ToggleStartup) == 7);
static_assert(static_cast<unsigned>(TrayCommand::ToggleWindowBalance) == 8);
static_assert(static_cast<unsigned>(TrayCommand::ToggleMicMute) == 9);
static_assert(kShowIconOption == 1);
static_assert(kNotifyOption == 2);
static_assert(kStartupOption == 4);
static_assert(kPanWindowsOption == 8);
static_assert(kMicRingOption == 16);
static_assert(kAutoMuteOption == 32);
static_assert(kShowMicIconOption == 64);
static_assert(static_cast<unsigned>(TrayCommand::ToggleMicIcon) == 12);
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

    Settings updated = g_settings;
    auto& output = updated.output;
    output.deviceId = device->id;
    output.rearBalance = rearBalance;
    output.fade = fade;
    SliderRatio(position, output.left, output.right);

    auto* callback = RegisterVolumeCallback(owner, g_preview.volume.get());
    if (!callback) return CommitResult::DeviceUnavailable;

    // Keep the existing lock until the preview has been applied and saved successfully.
    const bool applied = ApplyBalanceRatio(g_preview.volume.get(), output.left, output.right, g_preview.rearChannel,
                                          output.rearBalance, output.fade) != BalanceResult::Failed;
    if (!applied || !SaveSettings(ConfigPath(), updated)) {
        g_preview.volume->UnregisterControlChangeNotify(callback);
        callback->Release();
        g_preview.adjusting = true;
        EndBalancePreview(true);
        return applied ? CommitResult::SaveFailed : CommitResult::DeviceUnavailable;
    }

    AdoptAudioEndpoint(g_preview.endpoint.get(), g_preview.volume.get(), callback);
    g_settings = std::move(updated);
    EndBalancePreview(false);
    AudioMonitor::SelectOutput(g_settings.output.deviceId, g_settings.tray.panWindows);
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

BALANCE_EXPORT BOOL ConfirmAction(HWND owner, const wchar_t* instruction, const wchar_t* details,
                                  const wchar_t* action, BOOL warning) {
    constexpr int actionButton = 100;
    const TASKDIALOG_BUTTON button{actionButton, action};
    TASKDIALOGCONFIG dialog{};
    dialog.cbSize = sizeof(dialog);
    dialog.hwndParent = IsWindowVisible(owner) ? owner : nullptr;
    dialog.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT;
    dialog.dwCommonButtons = TDCBF_CLOSE_BUTTON;
    dialog.pszWindowTitle = L"Audio Balance Lock";
    dialog.pszMainIcon = warning ? TD_WARNING_ICON : TD_INFORMATION_ICON;
    dialog.pszMainInstruction = instruction;
    dialog.pszContent = details;
    dialog.cButtons = 1;
    dialog.pButtons = &button;
    dialog.nDefaultButton = IDCLOSE;

    int selection = IDCLOSE;
    if (SUCCEEDED(TaskDialogIndirect(&dialog, &selection, nullptr, nullptr)))
        return selection == actionButton;

    const std::wstring message = std::wstring(instruction) + L"\n\n" + details + L"\n\n" + action + L"?";
    return MessageBoxW(owner, message.c_str(), L"Audio Balance Lock",
                       MB_YESNO | (warning ? MB_ICONWARNING : MB_ICONINFORMATION) |
                       MB_DEFBUTTON2) == IDYES;
}

bool GetTrayIconBounds(RECT& bounds, const NOTIFYICONDATAW& tray) {
    NOTIFYICONIDENTIFIER icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = tray.hWnd;
    icon.uID = tray.uID;
    return SUCCEEDED(Shell_NotifyIconGetRect(&icon, &bounds));
}

BALANCE_EXPORT BOOL IsBalanceTrayIconPoint(LONG x, LONG y) {
    RECT bounds{};
    return g_iconAdded && GetTrayIconBounds(bounds, g_trayIcon) && PtInRect(&bounds, {x, y});
}
BALANCE_EXPORT void PositionBalancePopup(HWND window, LONG x, LONG y) {
    RECT bounds{};
    if (GetWindowRect(window, &bounds)) {
        const POINT position = BalancePopupPosition({x, y}, bounds.right - bounds.left, bounds.bottom - bounds.top);
        SetWindowPos(window, nullptr, position.x, position.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

BALANCE_EXPORT void FocusTrayIcon() {
    if (g_micAdded && (g_menuFromMic || !g_iconAdded)) Shell_NotifyIconW(NIM_SETFOCUS, &g_micIcon);
    else if (g_iconAdded) Shell_NotifyIconW(NIM_SETFOCUS, &g_trayIcon);
}

void ShowBalanceWindow(HWND owner, POINT anchor) {
    if (g_showBalancePopup) g_showBalancePopup(owner, anchor.x, anchor.y);
}

bool SetTrayIconVisible(bool visible) {
    if (visible == g_iconAdded) return true;
    if (!Shell_NotifyIconW(visible ? NIM_ADD : NIM_DELETE, &g_trayIcon)) return false;
    g_iconAdded = visible;
    // Explorer resets the callback version every time the icon is added.
    g_trayUsesVersion4 = false;
    if (visible) {
        g_trayIcon.uVersion = NOTIFYICON_VERSION_4;
        g_trayUsesVersion4 = Shell_NotifyIconW(NIM_SETVERSION, &g_trayIcon) != FALSE;
    }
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
    const auto& tray = g_settings.tray;
    return (tray.showIcon ? kShowIconOption : 0u) | (tray.notifyOnRestore ? kNotifyOption : 0u)
        | (StartsAtSignIn() ? kStartupOption : 0u) | (tray.panWindows ? kPanWindowsOption : 0u)
        | (tray.micRing ? kMicRingOption : 0u) | (tray.autoMute ? kAutoMuteOption : 0u)
        | (tray.showMicIcon ? kShowMicIconOption : 0u);
}

BALANCE_EXPORT int GetMicMute() {
    const auto volume = FindMicVolume();
    BOOL mute = FALSE;
    if (!volume || FAILED(volume->GetMute(&mute))) return -1;
    return mute ? 1 : 0;
}

HICON CreateMicIcon(int state, Capture capture) {
    const bool muted = state == 1;
    int id = muted ? IDI_MIC_UNKNOWN_MUTED : IDI_MIC_UNKNOWN;
    if (capture == Capture::Active) id = muted ? IDI_MIC_ACTIVE_MUTED : IDI_MIC_ACTIVE;
    if (capture == Capture::Idle) id = muted ? IDI_MIC_IDLE_MUTED : IDI_MIC_IDLE;
    return static_cast<HICON>(LoadImageW(g_nativeModule, MAKEINTRESOURCEW(id), IMAGE_ICON,
                                         GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
}

bool SetMicIconVisible(bool visible) {
    if (visible == g_micAdded) return true;
    if (!visible) {
        if (!Shell_NotifyIconW(NIM_DELETE, &g_micIcon)) return false;
        g_micAdded = false;
        return true;
    }
    if (!g_micIcon.hIcon) return false;
    g_micAdded = Shell_NotifyIconW(NIM_ADD, &g_micIcon) != FALSE;
    if (g_micAdded) {
        g_micIcon.uVersion = NOTIFYICON_VERSION_4;
        g_micUsesVersion4 = Shell_NotifyIconW(NIM_SETVERSION, &g_micIcon) != FALSE;
    }
    return g_micAdded;
}

void RefreshMicIcon(Capture capture, int state) {
    if (state != g_micState || capture != g_capture || !g_micIcon.hIcon) {
        const HICON image = CreateMicIcon(state, capture);
        if (!image) return;
        if (g_micIcon.hIcon) DestroyIcon(g_micIcon.hIcon);
        g_micIcon.hIcon = image;
        g_micState = state;
        g_capture = capture;
        std::wstring tip = capture == Capture::Active ? L"Microphone in use" :
            capture == Capture::Idle ? L"Microphone idle" : L"Microphone activity unknown";
        tip += state < 0 ? L" - mute unavailable" : state ? L" - muted" : L" - unmuted";
        lstrcpyW(g_micIcon.szTip, tip.c_str());
    } else if (g_micAdded) return;
    // The overlay uses the cached icon even when the standalone icon is hidden.
    if (!g_settings.tray.showMicIcon || (g_micDecorated && capture == Capture::Active && state >= 0)) return;
    if (g_micAdded && Shell_NotifyIconW(NIM_MODIFY, &g_micIcon)) return;
    g_micAdded = false;
    SetMicIconVisible(true);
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

BALANCE_EXPORT HICON CurrentMicIcon() {
    return g_micIcon.hIcon;
}

BALANCE_EXPORT int ActiveMicMute() {
    return g_capture == Capture::Active ? g_micState : -1;
}

// Only the app's own icon is removed. Explorer retains its privacy button.
BALANCE_EXPORT void SetMicDecorated(BOOL decorated) {
    g_micDecorated = decorated && ActiveMicMute() >= 0;
    SetMicIconVisible(g_settings.tray.showMicIcon && !g_micDecorated);
}

BALANCE_EXPORT void ExecuteTrayCommand(HWND hwnd, UINT selected, LONG x, LONG y) {
    switch (static_cast<TrayCommand>(selected)) {
    case TrayCommand::Restore:
        if (RestoreBalance() == BalanceResult::Failed)
            MessageBoxW(hwnd, L"The selected output is unavailable or could not be updated.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
        break;
    case TrayCommand::Configure:
        ShowBalanceWindow(hwnd, {x, y});
        break;
    case TrayCommand::Exit:
        g_shutdownApp();
        break;
    case TrayCommand::ToggleIcon: {
        auto preferences = g_settings.tray;
        preferences.showIcon = !preferences.showIcon;
        if (!SetTrayIconVisible(preferences.showIcon)) {
            MessageBoxW(hwnd, L"Windows could not update the tray icon.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
        } else if (!SaveTrayPreferences(preferences)) {
            SetTrayIconVisible(g_settings.tray.showIcon);
            MessageBoxW(hwnd, L"Could not save the tray setting. Check write access to the app folder.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
        }
        break;
    }
    case TrayCommand::ToggleNotifications: {
        auto preferences = g_settings.tray;
        preferences.notifyOnRestore = !preferences.notifyOnRestore;
        if (!SaveTrayPreferences(preferences))
            MessageBoxW(hwnd, L"Could not save the notification setting. Check write access to the app folder.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
        break;
    }
    case TrayCommand::ToggleStartup:
        if (!SetStartAtSignIn(!StartsAtSignIn())) {
            MessageBoxW(hwnd, L"Windows could not update the startup setting.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
        }
        break;
    case TrayCommand::ToggleWindowBalance: {
        auto preferences = g_settings.tray;
        const bool enable = !preferences.panWindows;
        preferences.panWindows = enable;
        if (enable && !WindowBalance::Start(hwnd, g_settings.windowPanStrength, g_showMoveNotice)) {
            MessageBoxW(hwnd, L"Windows could not start tracking window positions.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
            break;
        }
        if (!SaveTrayPreferences(preferences)) {
            if (enable) WindowBalance::Stop();
            MessageBoxW(hwnd, L"Could not save the window balance setting. Check write access to the app folder.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
            break;
        }
        if (!enable) WindowBalance::Stop();
        AudioMonitor::SelectOutput(g_settings.output.deviceId, enable);
        break;
    }
    case TrayCommand::ToggleAutoMute: {
        auto preferences = g_settings.tray;
        preferences.autoMute = !preferences.autoMute;
        if (SaveTrayPreferences(preferences))
            AudioMonitor::SetAutoMute(preferences.autoMute);
        else
            MessageBoxW(hwnd, L"Could not save the auto-mute setting. Check write access to the app folder.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
        break;
    }
    case TrayCommand::ToggleMicIcon: {
        auto preferences = g_settings.tray;
        preferences.showMicIcon = !preferences.showMicIcon;
        if (!SetMicIconVisible(preferences.showMicIcon && !g_micDecorated)) {
            MessageBoxW(hwnd, L"Windows could not update the microphone tray icon.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
        } else if (!SaveTrayPreferences(preferences)) {
            SetMicIconVisible(g_settings.tray.showMicIcon && !g_micDecorated);
            MessageBoxW(hwnd, L"Could not save the microphone icon setting. Check write access to the app folder.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
        }
        break;
    }
    case TrayCommand::ToggleMicRing: {
        auto preferences = g_settings.tray;
        preferences.micRing = !preferences.micRing;
        if (!SaveTrayPreferences(preferences))
            MessageBoxW(hwnd, L"Could not save the microphone ring setting. Check write access to the app folder.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
        break;
    }
    case TrayCommand::ToggleMicMute: {
        const auto volume = FindMicVolume();
        BOOL mute = FALSE;
        if (!volume || FAILED(volume->GetMute(&mute))) {
            MessageBoxW(hwnd, L"The default microphone is unavailable or could not be updated.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
            break;
        }
        if (FAILED(volume->SetMute(!mute, nullptr))) {
            MessageBoxW(hwnd, L"Windows could not change the microphone mute state.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
        }
        break;
    }
    }
}

BALANCE_EXPORT void MicRingClick(BOOL menu, LONG x, LONG y) {
    if (ActiveMicMute() < 0) return;
    if (menu) {
        g_menuFromMic = true;
        g_showTrayPopup(g_micIcon.hWnd, x, y);
    } else {
        ExecuteTrayCommand(g_micIcon.hWnd, static_cast<UINT>(TrayCommand::ToggleMicMute), x, y);
    }
}

void HandleTrayIconEvent(HWND hwnd, WPARAM wParam, LPARAM lParam, bool mic) {
    const auto& tray = mic ? g_micIcon : g_trayIcon;
    const bool version4 = mic ? g_micUsesVersion4 : g_trayUsesVersion4;
    const UINT event = version4 ? LOWORD(lParam) : static_cast<UINT>(lParam);
    if (version4 && HIWORD(lParam) != tray.uID) return;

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
    g_menuFromMic = mic;
    RECT bounds{};
    if (GetTrayIconBounds(bounds, tray))
        g_showTrayPopup(hwnd, bounds.right, bounds.top);
    else
        ShowTrayMenu(hwnd);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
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
        return 0;
    }
    if (msg == WM_DISPLAYCHANGE) WindowBalance::DisplayChanged();
    if (msg == WM_TIMER && wParam == WindowBalance::MoveTimer) {
        WindowBalance::UpdatePositions();
        return 0;
    }
    if (msg == AudioMonitor::PlaybackChanged) {
        AudioMonitor::AcknowledgePlayback();
        RefreshAudioEndpoint(hwnd);
        return 0;
    }
    if (msg == AudioMonitor::UnmuteFailed || msg == AudioMonitor::AutoMuteFailed) {
        const auto message = msg == AudioMonitor::AutoMuteFailed
            ? L"Windows could not automatically mute the microphone."
            : L"Windows could not unmute the microphone.";
        MessageBoxW(hwnd, message, L"Audio Balance Lock",
                    MB_OK | MB_ICONWARNING | MB_TOPMOST);
        return 0;
    }
    if (msg == AudioMonitor::MicChangedMessage) {
        const auto capture = static_cast<Capture>(wParam);
        const int mute = static_cast<int>(lParam);
        RefreshMicIcon(capture, mute);
        g_micChanged();
        return 0;
    }
    if (msg == WM_POWERBROADCAST && wParam == PBT_APMRESUMEAUTOMATIC)
        AudioMonitor::Reconnect();
    if (msg == WM_DISPLAYCHANGE && g_settings.tray.micRing) g_micChanged();
    if (g_taskbarCreated && msg == g_taskbarCreated) {
        g_iconAdded = false;
        g_micAdded = false;
        g_micDecorated = false;
        RefreshMicIcon(g_capture, g_micState);
        if (g_settings.tray.micRing) g_micChanged();
        if (g_settings.tray.showIcon) SetTrayIconVisible(true);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

BALANCE_EXPORT int RunBalanceTray(BOOL startedWithWindows, ShowPopupCallback showBalance,
                                 AppCallback runApp, AppCallback shutdownApp,
                                 ShowNoticeCallback showNotice, ShowPopupCallback showMenu,
                                 WindowBalance::MoveNotice showMoveNotice, AppCallback micChanged) {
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
        MessageBoxW(hwnd, L"Windows could not start tracking window positions.",
                    L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
    }
    RefreshAudioEndpoint(hwnd);

    g_trayIcon.cbSize = sizeof(g_trayIcon);
    g_trayIcon.hWnd = hwnd;
    g_trayIcon.uID = 1;
    g_trayIcon.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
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
    g_micIcon.cbSize = sizeof(g_micIcon);
    g_micIcon.hWnd = hwnd;
    g_micIcon.uID = 2;
    g_micIcon.uFlags = g_trayIcon.uFlags;
    g_micIcon.uCallbackMessage = kMicMessage;
    RefreshMicIcon(Capture::Unknown, GetMicMute());
    AudioMonitor::SetAutoMute(g_settings.tray.autoMute);
    if (!AudioMonitor::Start(hwnd, g_settings.output.deviceId, g_settings.tray.panWindows))
        MessageBoxW(hwnd, L"Audio change notifications are unavailable. Restart Audio Balance Lock.",
                    L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
    const bool iconVisible = g_settings.tray.showIcon && SetTrayIconVisible(true);
    if (!iconVisible && !startedWithWindows) {
        PostMessageW(hwnd, kOpenMenuMessage, 0, 0);
    }

    runApp();
    AudioMonitor::Stop();
    EndBalanceEdit();
    if (g_micAdded) Shell_NotifyIconW(NIM_DELETE, &g_micIcon);
    if (g_micIcon.hIcon) DestroyIcon(g_micIcon.hIcon);
    SetTrayIconVisible(false);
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
