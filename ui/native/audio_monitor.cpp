#include "audio_monitor.h"
#include "com_ptr.h"
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <audiopolicy.h>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <new>
#include <vector>

namespace AudioMonitor {
namespace {

// The callbacks never wait for the tray thread or call back into Core Audio.
// Events stay alive until the last outstanding COM callback has returned.
class Listener final : public IMMNotificationClient, public IAudioEndpointVolumeCallback,
                       public IAudioSessionNotification, public IAudioSessionEvents {
    LONG refs = 1;

    struct Pending {
        ComPtr<IAudioSessionControl> control;
        Pending* next;
    };
    std::atomic<Pending*> pending{nullptr};
public:
    std::atomic<int> lastMute{-1};
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE reconnect = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE refresh = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    void Drain(std::vector<ComPtr<IAudioSessionControl>>* sessions) {
        auto item = pending.exchange(nullptr);
        while (item) {
            auto next = item->next;
            if (sessions) sessions->push_back(std::move(item->control));
            delete item;
            item = next;
        }
    }
    ~Listener() {
        Drain(nullptr);
        if (stop) CloseHandle(stop);
        if (reconnect) CloseHandle(reconnect);
        if (refresh) CloseHandle(refresh);
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG left = InterlockedDecrement(&refs);
        if (!left) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        if (iid == IID_IUnknown || iid == __uuidof(IMMNotificationClient))
            *out = static_cast<IMMNotificationClient*>(this);
        else if (iid == __uuidof(IAudioEndpointVolumeCallback))
            *out = static_cast<IAudioEndpointVolumeCallback*>(this);
        else if (iid == __uuidof(IAudioSessionNotification))
            *out = static_cast<IAudioSessionNotification*>(this);
        else if (iid == __uuidof(IAudioSessionEvents))
            *out = static_cast<IAudioSessionEvents*>(this);
        else { *out = nullptr; return E_NOINTERFACE; }
        AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eCapture && role == eMultimedia) SetEvent(reconnect);
        if (flow == eRender && role == eConsole) SetEvent(refresh);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { SetEvent(reconnect); return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { SetEvent(reconnect); return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { SetEvent(reconnect); return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA data) override {
        if (data && lastMute.exchange(!!data->bMuted) != !!data->bMuted) SetEvent(refresh);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnSessionCreated(IAudioSessionControl* session) override {
        // The enumerator may not include a newly reported session. Keep its
        // reference until the MTA worker can subscribe outside the callback.
        auto item = new (std::nothrow) Pending;
        if (!item) return E_OUTOFMEMORY;
        session->AddRef();
        item->control.reset(session);
        item->next = pending.load();
        while (!pending.compare_exchange_weak(item->next, item)) {}
        SetEvent(refresh);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnStateChanged(AudioSessionState) override { SetEvent(refresh); return S_OK; }
    HRESULT STDMETHODCALLTYPE OnSessionDisconnected(AudioSessionDisconnectReason reason) override {
        SetEvent(reason == DisconnectReasonServerShutdown ? reconnect : refresh);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDisplayNameChanged(LPCWSTR, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnIconPathChanged(LPCWSTR, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnSimpleVolumeChanged(float, BOOL, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnChannelVolumeChanged(DWORD, float*, DWORD, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnGroupingParamChanged(LPCGUID, LPCGUID) override { return S_OK; }
};

Listener* listener = nullptr;
HANDLE thread = nullptr;
HANDLE promptAccepted = nullptr;
HANDLE autoMuteChanged = nullptr;
std::atomic<UINT> pendingPrompt{0};
std::atomic<UINT> acceptedPrompt{0};
std::mutex promptLock;
std::vector<DWORD> promptProcesses;
std::mutex configLock;
std::wstring selectedOutput;
bool watchSessions = false;
std::atomic<bool> playbackPending{false};
std::atomic<bool> autoMute{false};

constexpr bool ShouldMute(Capture previous, Capture current, int mute, bool enabled, bool applyNow = false) {
    if (!enabled || mute == 1) return false;
    return applyNow || (mute == 0 && previous == Capture::Active && current == Capture::Idle);
}

static_assert(ShouldMute(Capture::Unknown, Capture::Idle, 0, true, true));
static_assert(ShouldMute(Capture::Unknown, Capture::Active, 0, true, true));
static_assert(ShouldMute(Capture::Idle, Capture::Idle, 0, true, true));
static_assert(ShouldMute(Capture::Active, Capture::Active, 0, true, true));
static_assert(!ShouldMute(Capture::Idle, Capture::Idle, 0, false, true));
static_assert(!ShouldMute(Capture::Idle, Capture::Idle, 1, true, true));
static_assert(ShouldMute(Capture::Active, Capture::Idle, 0, true));
static_assert(!ShouldMute(Capture::Active, Capture::Active, 0, true));
static_assert(!ShouldMute(Capture::Active, Capture::Unknown, 0, true));
static_assert(!ShouldMute(Capture::Unknown, Capture::Idle, 0, true));
static_assert(!ShouldMute(Capture::Idle, Capture::Idle, 0, true));
static_assert(!ShouldMute(Capture::Active, Capture::Idle, 1, true));
static_assert(!ShouldMute(Capture::Active, Capture::Idle, -1, true));
static_assert(!ShouldMute(Capture::Active, Capture::Idle, 0, false));

constexpr bool ShouldAsk(Capture previous, Capture current, int mute) {
    return previous == Capture::Idle && current == Capture::Active && mute == 1;
}

static_assert(ShouldAsk(Capture::Idle, Capture::Active, 1));
static_assert(!ShouldAsk(Capture::Active, Capture::Active, 1));
static_assert(!ShouldAsk(Capture::Unknown, Capture::Active, 1));
static_assert(!ShouldAsk(Capture::Idle, Capture::Active, 0));
static_assert(!ShouldAsk(Capture::Idle, Capture::Active, -1));

void NotifyPlayback(HWND window) {
    if (!playbackPending.exchange(true) && !PostMessageW(window, PlaybackChanged, 0, 0))
        playbackPending = false;
}

struct ReleaseListener {
    void operator()(Listener* value) const { value->Release(); }
};

struct Endpoint {
    // Keep each endpoint's pending sessions separate across device switches.
    std::unique_ptr<Listener, ReleaseListener> sink{new Listener};
    Listener& events = *sink;
    bool subscribed = false;
    ComPtr<IAudioEndpointVolume> volume;
    ComPtr<IAudioSessionManager2> manager;
    std::vector<ComPtr<IAudioSessionControl>> controls;
    size_t tracked = 0;

    Endpoint(IMMDeviceEnumerator& devices, const std::wstring* output = nullptr) {
        IMMDevice* raw = nullptr;
        const HRESULT result = !output ? devices.GetDefaultAudioEndpoint(eCapture, eMultimedia, &raw) :
            output->empty() || *output == L"default" ? devices.GetDefaultAudioEndpoint(eRender, eConsole, &raw) :
            devices.GetDevice(output->c_str(), &raw);
        if (FAILED(result)) return;
        ComPtr<IMMDevice> device(raw);
        IAudioEndpointVolume* v = nullptr;
        if (!output && SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                                  reinterpret_cast<void**>(&v)))) {
            volume.reset(v);
            volume->RegisterControlChangeNotify(&events);
        }
        IAudioSessionManager2* m = nullptr;
        if (SUCCEEDED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(&m)))) {
            manager.reset(m);
            subscribed = SUCCEEDED(manager->RegisterSessionNotification(&events)) && ReadExisting();
        }
    }

    ~Endpoint() {
        if (manager) manager->UnregisterSessionNotification(&events);
        if (volume) volume->UnregisterControlChangeNotify(&events);
        for (auto& control : controls) control->UnregisterAudioSessionNotification(&events);
    }

    bool ReadExisting() {
        IAudioSessionEnumerator* raw = nullptr;
        if (FAILED(manager->GetSessionEnumerator(&raw))) return false;
        ComPtr<IAudioSessionEnumerator> sessions(raw);
        int count = 0;
        // GetCount arms new-session notifications.
        if (FAILED(sessions->GetCount(&count))) return false;
        for (int i = 0; i < count; ++i) {
            IAudioSessionControl* item = nullptr;
            if (SUCCEEDED(sessions->GetSession(i, &item))) controls.emplace_back(item);
        }
        return true;
    }

    // Take a snapshot only when a prompt is needed. A shared session returns
    // its creator's PID, which need not identify the app currently recording.
    std::vector<DWORD> ActiveProcesses() const {
        std::vector<DWORD> ids;
        for (const auto& control : controls) {
            AudioSessionState state;
            if (FAILED(control->GetState(&state)) || state != AudioSessionStateActive) continue;
            DWORD pid = 0;
            IAudioSessionControl2* raw = nullptr;
            if (SUCCEEDED(control->QueryInterface(IID_PPV_ARGS(&raw)))) {
                ComPtr<IAudioSessionControl2> details(raw);
                if (details->GetProcessId(&pid) != S_OK) pid = 0;
            }
            if (std::find(ids.begin(), ids.end(), pid) == ids.end()) ids.push_back(pid);
        }
        return ids;
    }

    Capture RefreshSessions() {
        events.Drain(&controls);
        for (size_t i = tracked; i < controls.size();) {
            auto& control = controls[i];
            if (FAILED(control->RegisterAudioSessionNotification(&events))) {
                subscribed = false;
                controls.erase(controls.begin() + i);
                continue;
            }
            ++i;
        }
        Capture result = subscribed ? Capture::Idle : Capture::Unknown;
        for (auto it = controls.begin(); it != controls.end();) {
            AudioSessionState state;
            const HRESULT status = (*it)->GetState(&state);
            if (FAILED(status) || state == AudioSessionStateExpired) {
                // A failed query is not evidence that capture stopped.
                if (FAILED(status) && result != Capture::Active) result = Capture::Unknown;
                (*it)->UnregisterAudioSessionNotification(&events);
                it = controls.erase(it);
            } else {
                // Keep inactive sessions subscribed so a restart is observed.
                if (state == AudioSessionStateActive) result = Capture::Active;
                ++it;
            }
        }
        tracked = controls.size();
        return result;
    }
};

void Watch(HWND window, Listener& events) {
    IMMDeviceEnumerator* raw = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&raw)))) return;
    ComPtr<IMMDeviceEnumerator> devices(raw);
    if (FAILED(devices->RegisterEndpointNotificationCallback(&events))) return;

    std::unique_ptr<Endpoint> mic, playback;
    // One worker sleeps until a device, mute or session notification arrives.
    enum Signal {
        StopWorker, DevicesChanged, OutputChanged, MicChanged, MicLost,
        AutoMuteChanged, Accept, SessionsChanged, OutputLost
    };
    int previousMute = -1;
    Capture previousCapture = Capture::Unknown;
    UINT sequence = 0;
    bool muteOnReady = autoMute.load();
    DWORD wake = DevicesChanged;
    while (wake != StopWorker && wake != WAIT_FAILED) {
        if (wake == DevicesChanged || wake == MicLost) {
            // A newly bound endpoint starts with a fresh baseline, never an idle edge.
            pendingPrompt = 0;
            previousCapture = Capture::Unknown;
            mic = std::make_unique<Endpoint>(*devices);
        }
        if (wake == AutoMuteChanged) muteOnReady = autoMute.load();
        if (wake == DevicesChanged || wake == MicLost || wake == MicChanged ||
            wake == AutoMuteChanged || wake == Accept) {
            const auto capture = mic->RefreshSessions();
            BOOL muted = FALSE;
            int mute = mic->volume && SUCCEEDED(mic->volume->GetMute(&muted)) ? !!muted : -1;
            // Consume startup/enable once a mic is available. Manual unmute then
            // lasts until the next active-to-idle transition.
            if (mic->volume && ShouldMute(previousCapture, capture, mute, autoMute.load(), muteOnReady)) {
                if (SUCCEEDED(mic->volume->SetMute(TRUE, nullptr))) mute = 1;
                else PostMessageW(window, AutoMuteFailed, 0, 0);
            }
            if (mic->volume) muteOnReady = false;
            // Only accept an answer for the same uninterrupted muted capture.
            // Recheck on the audio thread before writing to the original endpoint.
            if (capture != Capture::Active || mute != 1) pendingPrompt = 0;
            else if (ShouldAsk(previousCapture, capture, mute)) {
                auto ids = mic->ActiveProcesses();
                std::lock_guard<std::mutex> guard(promptLock);
                promptProcesses = std::move(ids);
                pendingPrompt = ++sequence;
            }
            if (wake == Accept) {
                UINT answer = acceptedPrompt.exchange(0);
                if (answer && pendingPrompt.compare_exchange_strong(answer, 0)) {
                    if (SUCCEEDED(mic->volume->SetMute(FALSE, nullptr))) mute = 0;
                    else PostMessageW(window, UnmuteFailed, 0, 0);
                }
            }
            mic->events.lastMute.store(mute);
            if (wake != MicChanged || capture != previousCapture || mute != previousMute) {
                previousCapture = capture;
                previousMute = mute;
                PostMessageW(window, MicChangedMessage, static_cast<WPARAM>(capture), mute);
            }
        }
        if (wake == DevicesChanged || wake == OutputChanged || wake == OutputLost) {
            std::wstring id;
            bool enabled;
            {
                std::lock_guard<std::mutex> guard(configLock);
                enabled = watchSessions;
                id = selectedOutput;
            }
            playback.reset();
            if (enabled) playback = std::make_unique<Endpoint>(*devices, &id);
        }
        if (wake == DevicesChanged || wake == OutputChanged || wake == OutputLost || wake == SessionsChanged) {
            if (playback) playback->RefreshSessions();
            NotifyPlayback(window);
        }
        HANDLE signals[] = {events.stop, events.reconnect, events.refresh,
                            mic->events.refresh, mic->events.reconnect, autoMuteChanged, promptAccepted,
                            playback ? playback->events.refresh : nullptr,
                            playback ? playback->events.reconnect : nullptr};
        wake = WaitForMultipleObjects(playback ? ARRAYSIZE(signals) : SessionsChanged, signals, FALSE, INFINITE);
    }
    devices->UnregisterEndpointNotificationCallback(&events);
}

DWORD WINAPI Run(void* window) {
    if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
        Watch(static_cast<HWND>(window), *listener);
        CoUninitialize();
    }
    return 0;
}
}

UINT PendingPrompt() {
    return pendingPrompt.load();
}

int PromptProcesses(UINT token, DWORD* ids, int capacity) {
    std::lock_guard<std::mutex> guard(promptLock);
    if (!token || token != pendingPrompt.load() || !ids || capacity <= 0) return 0;
    const int count = static_cast<int>(promptProcesses.size());
    std::copy_n(promptProcesses.begin(), (std::min)(capacity, count), ids);
    return count;
}

void AcceptPrompt(UINT token) {
    if (!token || !promptAccepted || token != pendingPrompt.load()) return;
    acceptedPrompt = token;
    SetEvent(promptAccepted);
}

void SetAutoMute(bool enabled) {
    if (autoMute.exchange(enabled) != enabled && autoMuteChanged) SetEvent(autoMuteChanged);
}

void AcknowledgePlayback() {
    playbackPending = false;
}

void SelectOutput(const std::wstring& output, bool panWindows) {
    std::lock_guard<std::mutex> guard(configLock);
    selectedOutput = output;
    watchSessions = panWindows;
    if (listener) SetEvent(listener->refresh);
}

bool Start(HWND window, const std::wstring& output, bool panWindows) {
    SelectOutput(output, panWindows);
    listener = new Listener;
    promptAccepted = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    autoMuteChanged = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (autoMuteChanged && promptAccepted && listener->stop && listener->reconnect && listener->refresh)
        thread = CreateThread(nullptr, 0, Run, window, 0, nullptr);
    if (!thread) { Stop(); return false; }
    return true;
}

void Reconnect() {
    if (listener) SetEvent(listener->reconnect);
}

void Stop() {
    if (thread) {
        SetEvent(listener->stop);
        WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
        thread = nullptr;
    }
    if (autoMuteChanged) CloseHandle(autoMuteChanged);
    autoMuteChanged = nullptr;
    if (promptAccepted) CloseHandle(promptAccepted);
    promptAccepted = nullptr;
    if (listener) listener->Release();
    listener = nullptr;
}
}
