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
#include <new>
#include <memory>
#include <string>
#include <vector>

#include "app-resource.h"

// Global State
std::wstring g_savedDeviceId = L"default";
float g_savedLeft = 1.0f;
float g_savedRight = 1.0f;
IAudioEndpointVolume* g_pEndpointVolume = NULL;
IMMDevice* g_pCurrentDevice = nullptr;
constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kRestoreMessage = WM_APP + 2;
constexpr UINT kOpenMenuMessage = WM_APP + 3;
constexpr wchar_t kTrayWindowClass[] = L"AudioBalanceTray";
constexpr wchar_t kStartupKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kStartupEntry[] = L"AudioBalanceLock";
constexpr UINT_PTR kNoticeTimer = 1;
NOTIFYICONDATAW g_trayIcon{};
UINT g_taskbarCreated = 0;
bool g_iconAdded = false;
bool g_showTrayIcon = true;
bool g_notifyOnRestore = true;
bool g_menuOpen = false;
HWND g_noticeWindow = nullptr;
constexpr int kBalanceSlider = 10;
constexpr int kBalanceLabel = 11;
constexpr int kDevicePicker = 12;
constexpr int kRearSlider = 13;
constexpr int kRearLabel = 14;
constexpr int kFadeSlider = 15;
constexpr int kFadeLabel = 16;
int g_savedRearPosition = 101;
int g_savedFade = 0;
int g_lockedRear = -1;

struct OutputDevice {
    std::wstring id;
    std::wstring name;
};

std::vector<OutputDevice> g_balanceDevices;
HWND g_balanceWindow = nullptr;
constexpr GUID kBalanceChange = {0x64a19e42, 0x4fa6, 0x4e9f, {0xa8, 0x66, 0xd7, 0x91, 0x50, 0xe4, 0x68, 0x20}};

bool SetBalanceLevels(IAudioEndpointVolume* volume, float left, float right, UINT first = 0) {
    if (!volume || !std::isfinite(left) || !std::isfinite(right)
        || left < 0.0f || left > 1.0f || right < 0.0f || right > 1.0f) return false;
    UINT channels = 0;
    if (FAILED(volume->GetChannelCount(&channels)) || first >= channels || channels - first < 2) return false;
    bool restored = false;
    const float levels[] = {left, right};
    for (UINT channel = 0; channel < 2; ++channel) {
        float current = 0.0f;
        if (SUCCEEDED(volume->GetChannelVolumeLevelScalar(first + channel, &current))
            && std::fabs(current - levels[channel]) > 0.001f) {
            if (SUCCEEDED(volume->SetChannelVolumeLevelScalar(
                    first + channel, levels[channel], &kBalanceChange))) {
                restored = true;
            }
        }
    }
    return restored;
}

bool ApplyBalanceRatio(IAudioEndpointVolume* volume, float left, float right, UINT first = 0) {
    float master = 0.0f;
    if (!volume || FAILED(volume->GetMasterVolumeLevelScalar(&master))) return false;

    // Older configurations saved absolute levels. Normalize either format
    // before applying the ratio at the user's current master volume.
    const float peak = (std::max)(left, right);
    if (peak <= 0.0f) return SetBalanceLevels(volume, master, master, first);
    return SetBalanceLevels(volume, master * (left / peak), master * (right / peak), first);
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

bool ApplySpeakerBalance(IAudioEndpointVolume* volume, int rear, float left, float right,
                         int rearPosition, int fade) {
    if (rear < 0 || rearPosition < -100 || rearPosition > 100) {
        return ApplyBalanceRatio(volume, left, right);
    }
    float master = 0.0f;
    if (!volume || FAILED(volume->GetMasterVolumeLevelScalar(&master))) return false;

    const float offset = static_cast<float>(rearPosition) / 100.0f;
    const float rearLeft = 1.0f - (std::max)(offset, 0.0f);
    const float rearRight = 1.0f + (std::min)(offset, 0.0f);
    const float frontPeak = (std::max)(left, right);
    const float fadeFraction = static_cast<float>(std::clamp(fade, -100, 100)) / 100.0f;
    const float frontLevel = master * (1.0f - (std::max)(fadeFraction, 0.0f));
    const float rearLevel = master * (1.0f + (std::min)(fadeFraction, 0.0f));
    const bool frontChanged = SetBalanceLevels(volume,
        frontPeak > 0.0f ? (left / frontPeak) * frontLevel : frontLevel,
        frontPeak > 0.0f ? (right / frontPeak) * frontLevel : frontLevel);
    const bool rearChanged = SetBalanceLevels(volume, rearLeft * rearLevel, rearRight * rearLevel, rear);
    return frontChanged || rearChanged;
}

bool RestoreBalance() {
    return ApplySpeakerBalance(g_pEndpointVolume, g_lockedRear, g_savedLeft, g_savedRight,
                               g_savedRearPosition, g_savedFade);
}

class VolumeCallback final : public IAudioEndpointVolumeCallback {
    LONG refCount = 1;
    HWND window;

public:
    explicit VolumeCallback(HWND hwnd) : window(hwnd) {}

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
        if (notification->guidEventContext != kBalanceChange) {
            PostMessageW(window, kRestoreMessage, 0, 0);
        }
        return S_OK;
    }
};

VolumeCallback* g_callback = nullptr;

HRESULT CreateDeviceEnumerator(IMMDeviceEnumerator** enumerator) {
    return CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                            __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(enumerator));
}

void CleanupAudio() {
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

bool OpenAudioEndpoint(const std::wstring& deviceId, IMMDevice** endpoint,
                       IAudioEndpointVolume** volume) {
    IMMDeviceEnumerator* enumerator = nullptr;
    if (FAILED(CreateDeviceEnumerator(&enumerator))) return false;

    IMMDevice* device = nullptr;
    const HRESULT found = (deviceId.empty() || deviceId == L"default")
        ? enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)
        : enumerator->GetDevice(deviceId.c_str(), &device);
    enumerator->Release();
    if (FAILED(found)) return false;

    const HRESULT activated = device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                                reinterpret_cast<void**>(volume));
    if (FAILED(activated)) {
        device->Release();
        return false;
    }

    *endpoint = device;
    return true;
}

bool SetAudioEndpoint(HWND hwnd, IMMDevice* device, IAudioEndpointVolume* volume) {
    auto* callback = new (std::nothrow) VolumeCallback(hwnd);
    if (!callback || FAILED(volume->RegisterControlChangeNotify(callback))) {
        if (callback) callback->Release();
        return false;
    }

    device->AddRef();
    volume->AddRef();
    CleanupAudio();
    g_pCurrentDevice = device;
    g_lockedRear = FindRearPair(device, volume);
    g_pEndpointVolume = volume;
    g_callback = callback;
    return true;
}

bool InitAudio(HWND hwnd, const std::wstring& deviceId) {
    IMMDevice* device = nullptr;
    IAudioEndpointVolume* volume = nullptr;
    if (!OpenAudioEndpoint(deviceId, &device, &volume)) return false;

    const bool attached = SetAudioEndpoint(hwnd, device, volume);
    volume->Release();
    device->Release();
    return attached;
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

void SaveConfig() {
    const auto path = ConfigPath();
    if (path.empty()) return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"w") != 0) return;
    if (f) {
        fwprintf(f, L"%ls %f %f %d %d %d %d\n", g_savedDeviceId.c_str(), g_savedLeft, g_savedRight,
                 g_showTrayIcon ? 1 : 0, g_notifyOnRestore ? 1 : 0, g_savedRearPosition, g_savedFade);
        fclose(f);
    }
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

bool PopulateDevicePicker(HWND picker) {
    g_balanceDevices = GetOutputDevices();
    const auto current = std::find_if(g_balanceDevices.begin(), g_balanceDevices.end(),
        [](const OutputDevice& device) { return device.id == g_savedDeviceId; });
    if (current == g_balanceDevices.end()) {
        g_balanceDevices.push_back({g_savedDeviceId, L"Previously selected output (unavailable)"});
    }

    int selected = 0;
    for (size_t i = 0; i < g_balanceDevices.size(); ++i) {
        const auto& device = g_balanceDevices[i];
        const LRESULT row = SendMessageW(picker, CB_ADDSTRING, 0,
                                         reinterpret_cast<LPARAM>(device.name.c_str()));
        if (row < 0) return false;
        if (device.id == g_savedDeviceId) selected = static_cast<int>(row);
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
    int rear = -1;
    float rearLeft = 0.0f;
    float rearRight = 0.0f;
    float rearMaster = 0.0f;
    int rearPosition = 101;
    int fade = 0;
};

BalancePreview g_preview;

void EndBalancePreview(bool restore) {
    if (!g_preview.volume) return;
    if (restore && g_preview.adjusting) {
        float master = 0.0f;
        if (g_preview.rear >= 0 && g_preview.rearMaster > 0.0f
            && SUCCEEDED(g_preview.volume->GetMasterVolumeLevelScalar(&master))) {
            const float scale = master / g_preview.rearMaster;
            SetBalanceLevels(g_preview.volume,
                std::clamp(g_preview.originalLeft * scale, 0.0f, 1.0f),
                std::clamp(g_preview.originalRight * scale, 0.0f, 1.0f));
            SetBalanceLevels(g_preview.volume,
                std::clamp(g_preview.rearLeft * scale, 0.0f, 1.0f),
                std::clamp(g_preview.rearRight * scale, 0.0f, 1.0f), g_preview.rear);
        } else if (g_preview.targetsLockedDevice && g_savedRearPosition <= 100) {
            RestoreBalance();
        } else {
            ApplyBalanceRatio(g_preview.volume, g_preview.originalLeft, g_preview.originalRight);
        }
    }
    g_preview.volume->Release();
    g_preview.endpoint->Release();
    g_preview = {};
}

const OutputDevice* SelectedOutput(HWND window) {
    const LRESULT selected = SendDlgItemMessageW(window, kDevicePicker, CB_GETCURSEL, 0, 0);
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

    g_preview.rear = FindRearPair(g_preview.endpoint, g_preview.volume);
    if (g_preview.rear >= 0
        && (FAILED(g_preview.volume->GetChannelVolumeLevelScalar(g_preview.rear, &g_preview.rearLeft))
            || FAILED(g_preview.volume->GetChannelVolumeLevelScalar(g_preview.rear + 1, &g_preview.rearRight))
            || FAILED(g_preview.volume->GetMasterVolumeLevelScalar(&g_preview.rearMaster)))) {
        g_preview.rear = -1;
    }

    if (g_pCurrentDevice) {
        LPWSTR previewId = nullptr;
        LPWSTR lockedId = nullptr;
        g_preview.targetsLockedDevice =
            SUCCEEDED(g_preview.endpoint->GetId(&previewId))
            && SUCCEEDED(g_pCurrentDevice->GetId(&lockedId))
            && lstrcmpW(previewId, lockedId) == 0;
        CoTaskMemFree(previewId);
        CoTaskMemFree(lockedId);
    }
    if (g_preview.targetsLockedDevice && g_preview.originalLeft == 0.0f
                                      && g_preview.originalRight == 0.0f) {
        g_preview.originalLeft = g_savedLeft;
        g_preview.originalRight = g_savedRight;
    }
    return true;
}

void SliderRatio(HWND window, float& left, float& right) {
    const float position = static_cast<float>(
        SendDlgItemMessageW(window, kBalanceSlider, TBM_GETPOS, 0, 0)) / 100.0f;
    left = position > 0.0f ? 1.0f - position : 1.0f;
    right = position < 0.0f ? 1.0f + position : 1.0f;
}

void PreviewSliderMove(HWND window) {
    UpdateBalanceLabel(window);
    const auto* device = SelectedOutput(window);
    if (!device || !PrepareBalancePreview(*device)) return;

    SliderRatio(window, g_preview.previewLeft, g_preview.previewRight);
    if (g_preview.rear >= 0) {
        g_preview.rearPosition = static_cast<int>(
            SendDlgItemMessageW(window, kRearSlider, TBM_GETPOS, 0, 0));
        g_preview.fade = static_cast<int>(SendDlgItemMessageW(window, kFadeSlider, TBM_GETPOS, 0, 0));
    }
    g_preview.adjusting = true;
    ApplySpeakerBalance(g_preview.volume, g_preview.rear, g_preview.previewLeft,
                        g_preview.previewRight, g_preview.rearPosition, g_preview.fade);
}

void PreviewOutputChanged(HWND window, bool opening = false) {
    EndBalancePreview(true);
    const auto* device = SelectedOutput(window);
    const bool ready = device && PrepareBalancePreview(*device);
    const bool hasRear = ready && g_preview.rear >= 0;
    ShowWindow(GetDlgItem(window, kRearSlider), hasRear ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(window, kRearLabel), hasRear ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(window, kFadeSlider), hasRear ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(window, kFadeLabel), hasRear ? SW_SHOW : SW_HIDE);
    RECT client{};
    GetClientRect(window, &client);
    const int height = hasRear ? 370 : 222;
    const int buttonY = hasRear ? 325 : 183;
    SetWindowPos(GetDlgItem(window, IDOK), nullptr, 170, buttonY, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    SetWindowPos(GetDlgItem(window, IDCANCEL), nullptr, 266, buttonY, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    RECT bounds{};
    GetWindowRect(window, &bounds);
    const LONG width = bounds.right - bounds.left;
    const LONG newHeight = bounds.bottom - bounds.top + height - client.bottom;
    MONITORINFO monitor{sizeof(monitor)};
    LONG top = bounds.top;
    if (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) {
        top = (std::max)(monitor.rcWork.top, (std::min)(top, monitor.rcWork.bottom - newHeight));
    }
    SetWindowPos(window, nullptr, bounds.left, top, width, newHeight, SWP_NOZORDER | SWP_NOACTIVATE);
    if (!ready) return;
    if (hasRear) {
        const float peak = (std::max)(g_preview.rearLeft, g_preview.rearRight);
        const int position = g_preview.targetsLockedDevice && g_savedRearPosition <= 100
            ? g_savedRearPosition : peak > 0.0f
            ? static_cast<int>(std::lround(100.0f * (g_preview.rearRight - g_preview.rearLeft) / peak))
            : 0;
        SendDlgItemMessageW(window, kRearSlider, TBM_SETPOS, TRUE, position);
        const float frontPeak = (std::max)(g_preview.originalLeft, g_preview.originalRight);
        const float pairPeak = (std::max)(frontPeak, peak);
        const int fade = g_preview.targetsLockedDevice && g_savedRearPosition <= 100
            ? g_savedFade : pairPeak > 0.0f
            ? static_cast<int>(std::lround(100.0f * (peak - frontPeak) / pairPeak)) : 0;
        SendDlgItemMessageW(window, kFadeSlider, TBM_SETPOS, TRUE, fade);
    }
    const float left = opening ? g_savedLeft : g_preview.originalLeft;
    const float right = opening ? g_savedRight : g_preview.originalRight;
    const float level = (std::max)(left, right);
    const int position = level > 0.0f
        ? static_cast<int>(std::lround(100.0f * (right - left) / level))
        : 0;
    SendDlgItemMessageW(window, kBalanceSlider, TBM_SETPOS, TRUE, position);
    UpdateBalanceLabel(window);
    // Take a fresh snapshot when the user starts moving the slider.
    EndBalancePreview(false);
}

LRESULT CALLBACK BalanceWndProc(HWND window, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_HSCROLL && lParam) {
        const int id = GetDlgCtrlID(reinterpret_cast<HWND>(lParam));
        if (id != kBalanceSlider && id != kRearSlider && id != kFadeSlider) return DefWindowProcW(window, msg, wParam, lParam);
        PreviewSliderMove(window);
        return 0;
    }
    if (msg == DM_GETDEFID) return MAKELRESULT(IDOK, DC_HASDEFID);
    if (msg == WM_COMMAND) {
        switch (LOWORD(wParam)) {
        case kDevicePicker:
            if (HIWORD(wParam) == CBN_SELCHANGE) PreviewOutputChanged(window);
            return 0;
        case IDOK: {
            const auto* device = SelectedOutput(window);
            if (!device || !PrepareBalancePreview(*device)
                || !SetAudioEndpoint(GetWindow(window, GW_OWNER), g_preview.endpoint, g_preview.volume)) {
                MessageBoxW(window, L"Choose an available output device with at least two channels.",
                            L"Set Balance", MB_OK | MB_ICONWARNING);
                return 0;
            }
            g_savedDeviceId = device->id;
            SliderRatio(window, g_savedLeft, g_savedRight);
            g_savedRearPosition = g_preview.rear >= 0
                ? static_cast<int>(SendDlgItemMessageW(window, kRearSlider, TBM_GETPOS, 0, 0)) : 101;
            g_savedFade = g_preview.rear >= 0
                ? static_cast<int>(SendDlgItemMessageW(window, kFadeSlider, TBM_GETPOS, 0, 0)) : 0;
            RestoreBalance();
            SaveConfig();
            EndBalancePreview(false);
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

void ShowBalanceWindow(HWND owner, POINT anchor) {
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
    RECT size{0, 0, 370, 298};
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
    HWND rearLabel = addControl(L"STATIC", L"Rear balance (left / right)", SS_CENTER,
                                18, 174, 334, 19, kRearLabel);
    HWND rearSlider = addControl(TRACKBAR_CLASSW, L"", WS_TABSTOP | TBS_AUTOTICKS,
                                 15, 195, 340, 38, kRearSlider);
    HWND fadeLabel = addControl(L"STATIC", L"Fade (front / rear)", SS_CENTER,
                                18, 246, 334, 19, kFadeLabel);
    HWND fadeSlider = addControl(TRACKBAR_CLASSW, L"", WS_TABSTOP | TBS_AUTOTICKS,
                                 15, 267, 340, 38, kFadeSlider);
    HWND apply = addControl(L"BUTTON", L"Apply", WS_TABSTOP | BS_DEFPUSHBUTTON,
                            170, 253, 86, 29, IDOK);
    HWND cancel = addControl(L"BUTTON", L"Cancel", WS_TABSTOP | BS_PUSHBUTTON,
                             266, 253, 86, 29, IDCANCEL);
    if (!picker || !slider || !label || !rearLabel || !rearSlider || !fadeLabel || !fadeSlider || !apply || !cancel || !PopulateDevicePicker(picker)) {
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
    SendMessageW(rearSlider, TBM_SETRANGEMIN, FALSE, -100);
    SendMessageW(rearSlider, TBM_SETRANGEMAX, TRUE, 100);
    SendMessageW(rearSlider, TBM_SETTICFREQ, 50, 0);
    SendMessageW(fadeSlider, TBM_SETRANGEMIN, FALSE, -100);
    SendMessageW(fadeSlider, TBM_SETRANGEMAX, TRUE, 100);
    SendMessageW(fadeSlider, TBM_SETTICFREQ, 50, 0);
    PreviewOutputChanged(window, true);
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

void ShowRestoreNotice(HWND owner) {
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
        RestoreBalance();
        break;
    case 2:
        ShowBalanceWindow(hwnd, position);
        break;
    case 4:
        PostQuitMessage(0);
        break;
    case 5:
        if (SetTrayIconVisible(!g_showTrayIcon)) {
            g_showTrayIcon = !g_showTrayIcon;
            SaveConfig();
        } else {
            MessageBoxW(hwnd, L"Windows could not update the tray icon.",
                        L"Audio Balance Lock", MB_OK | MB_ICONWARNING);
        }
        break;
    case 6:
        g_notifyOnRestore = !g_notifyOnRestore;
        SaveConfig();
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
        if (g_preview.adjusting && g_preview.targetsLockedDevice) {
            ApplySpeakerBalance(g_preview.volume, g_preview.rear, g_preview.previewLeft,
                                g_preview.previewRight, g_preview.rearPosition, g_preview.fade);

        } else if (RestoreBalance() && g_notifyOnRestore) {
            ShowRestoreNotice(hwnd);
        }
        return 0;
    }
    if (g_taskbarCreated && msg == g_taskbarCreated) {
        g_iconAdded = false;
        if (g_showTrayIcon) SetTrayIconVisible(true);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR commandLine, int) {
    if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS)) return 1;
    const bool startedWithWindows = lstrcmpiA(commandLine, "--startup") == 0;
    const std::unique_ptr<void, decltype(&CloseHandle)> instanceLock(
        CreateMutexW(nullptr, FALSE, L"Local\\AudioBalanceLock.Tray"), CloseHandle);
    const DWORD lockError = GetLastError();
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
    const auto config = ConfigPath();
    FILE* f = nullptr;
    if (!config.empty()) _wfopen_s(&f, config.c_str(), L"r");
    if (f) {
        wchar_t devBuf[256]{};
        float left = 0.0f;
        float right = 0.0f;
        int showTrayIcon = 1;
        int notifyOnRestore = 1;
        int rearPosition = 101;
        int fade = 0;
        const int fields = fwscanf_s(f, L"%255ls %f %f %d %d %d %d", devBuf,
                                   static_cast<unsigned>(sizeof(devBuf) / sizeof(devBuf[0])), &left, &right,
                                   &showTrayIcon, &notifyOnRestore, &rearPosition, &fade);
        if (fields >= 7 && fade >= -100 && fade <= 100) g_savedFade = fade;
        if (fields >= 6 && rearPosition >= -100 && rearPosition <= 100) {
            g_savedRearPosition = rearPosition;
        }
        if (fields >= 3
            && left >= 0.0f && left <= 1.0f && right >= 0.0f && right <= 1.0f) {
            g_savedDeviceId = devBuf;
            g_savedLeft = left;
            g_savedRight = right;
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
    InitAudio(hwnd, g_savedDeviceId);

    g_trayIcon.cbSize = sizeof(g_trayIcon);
    g_trayIcon.hWnd = hwnd;
    g_trayIcon.uID = 1;
    g_trayIcon.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_trayIcon.uCallbackMessage = kTrayMessage;
    const int iconWidth = GetSystemMetrics(SM_CXSMICON);
    const int iconHeight = GetSystemMetrics(SM_CYSMICON);
    HICON trayImage = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_AUDIO_BALANCE),
                                                 IMAGE_ICON, iconWidth, iconHeight, 0));
    g_trayIcon.hIcon = trayImage ? trayImage : LoadIconW(nullptr, IDI_APPLICATION);
    lstrcpynW(g_trayIcon.szTip, L"Audio Balance Lock", static_cast<int>(sizeof(g_trayIcon.szTip) / sizeof(g_trayIcon.szTip[0])));
    const bool iconVisible = g_showTrayIcon && SetTrayIconVisible(true);
    if (!iconVisible && !startedWithWindows) {
        PostMessageW(hwnd, kOpenMenuMessage, 0, 0);
    }

    MSG msg{};
    int result;
    while ((result = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        if (!g_balanceWindow || !IsDialogMessageW(g_balanceWindow, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    SetTrayIconVisible(false);
    if (g_balanceWindow) DestroyWindow(g_balanceWindow);

    CleanupAudio();
    if (trayImage) DestroyIcon(trayImage);
    DestroyWindow(hwnd);
    CoUninitialize();
    return result < 0 ? 1 : 0;
}
