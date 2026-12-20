#include "audio_monitor.h"
#include "com_ptr.h"
#include "microphone_group.h"
#include "playback_route.h"
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <functiondiscoverykeys_devpkey.h>
#include <audiopolicy.h>
#include <algorithm>
#include <atomic>
#include <climits>
#include <mutex>
#include <new>
#include <vector>

namespace AudioMonitor {
namespace {

// Distinguish our own endpoint writes from external mute notifications.
constexpr GUID muteContext{0xf2182634, 0x7340, 0x486c, {0x80, 0xf8, 0xad, 0x2e, 0x58, 0x31, 0x71, 0x64}};

// LLVM-MinGW declares PKEY_AudioEngine_DeviceFormat but omits its library definition.
constexpr PROPERTYKEY deviceFormat = {
    {0xf19f064d, 0x082c, 0x4e27, {0xbc, 0x73, 0x68, 0x82, 0xa1, 0xbb, 0x8e, 0x4c}}, 0
};
std::atomic<bool> channelsPending{false};
std::atomic<bool> outputRebound{false};

// Each group shares wake handles. Callbacks retain the handles across teardown.
struct Signals {
    std::atomic<HWND> playbackWindow{nullptr};
    HANDLE reconnect = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE refresh = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ~Signals() {
        if (reconnect) CloseHandle(reconnect);
        if (refresh) CloseHandle(refresh);
    }
};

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
    std::atomic<bool> sessionsDirty{true};
    std::atomic<int> lastMute{-1};
    std::atomic<bool> externalMute{false};
    std::atomic<bool> externalUnmute{false};
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::shared_ptr<Signals> signals;
    HANDLE reconnect, refresh;
    explicit Listener(std::shared_ptr<Signals> shared = nullptr)
        : signals(shared ? shared : std::make_shared<Signals>()),
          reconnect(signals->reconnect), refresh(signals->refresh) {}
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
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY key) override {
        if (IsEqualPropertyKey(key, deviceFormat) || IsEqualPropertyKey(key, PKEY_Device_DriverVersion)) {
            outputRebound = true;
            SetEvent(refresh);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA data) override {
        if (data) {
            const int muted = !!data->bMuted;
            const int previous = lastMute.exchange(muted);
            if (previous != muted && !IsEqualGUID(data->guidEventContext, muteContext)) {
                // Keep a mute even if a second notification arrives before the worker wakes.
                if (muted && previous == 0) externalMute = true;
                if (!muted && previous == 1) externalUnmute = true;
                SetEvent(refresh);
            }
        }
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
        sessionsDirty = true;
        SetEvent(refresh);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnStateChanged(AudioSessionState) override {
        sessionsDirty = true;
        SetEvent(refresh);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnSessionDisconnected(AudioSessionDisconnectReason reason) override {
        sessionsDirty = true;
        SetEvent(reason == DisconnectReasonServerShutdown ? reconnect : refresh);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDisplayNameChanged(LPCWSTR, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnIconPathChanged(LPCWSTR, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnSimpleVolumeChanged(float, BOOL, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnChannelVolumeChanged(DWORD count, float*, DWORD, LPCGUID context) override {
        if (count != 2 || (context && IsEqualGUID(*context, SessionChange))) return S_OK;
        const HWND window = signals->playbackWindow.load();
        if (window && !channelsPending.exchange(true) && !PostMessageW(window, ChannelsChanged, 0, 0))
            channelsPending = false;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnGroupingParamChanged(LPCGUID, LPCGUID) override { return S_OK; }
};

Listener* listener = nullptr;
HANDLE thread = nullptr;
HANDLE muteCommand = nullptr;
HANDLE autoMuteChanged = nullptr;
// Zero is a mute command. Unmute carries the exact input binding seen by the tray.
constexpr UINT NoCommand = UINT_MAX;
std::atomic<UINT> requestedMute{NoCommand};
std::atomic<UINT> pendingPrompt{0};
std::atomic<UINT> acceptedPrompt{0};
std::mutex promptLock;
std::atomic<bool> promptsEnabled{true};
std::vector<DWORD> promptProcesses;
std::mutex routeLock;
std::vector<PlayingOutput> playing;
std::wstring defaultOutput;
std::atomic<bool> playbackPending{false};
std::atomic<bool> autoMute{false};
std::atomic<bool> allMicrophones{false};

// The first readable state seeds the lock. Once released, merely observing a
// muted input (including after a device switch) must not engage the lock.
struct MasterMute {
    int target = -1;

    constexpr void Observe(int actual, bool externalMute, bool idleMute) {
        if (externalMute || idleMute) target = 1;
        else if (target < 0) target = actual;
    }
};

static_assert([] {
    MasterMute state;
    state.Observe(0, false, false);
    state.Observe(-1, false, false); // Disconnect.
    state.Observe(1, false, false);  // The replacement is already muted.
    state.Observe(1, false, false);  // Capture starts later.
    if (state.target != 0) return false;
    state.Observe(0, false, false);  // A live device stays live.
    if (state.target != 0) return false;
    state.Observe(1, true, false);   // An explicit external mute engages protection.
    state.Observe(0, false, false);
    return state.target == 1;
}());
static_assert([] {
    MasterMute rapid{0}, idle{0}, startup{1}, initiallyMuted;
    rapid.Observe(0, true, false);
    idle.Observe(0, false, true);
    startup.Observe(0, false, false);
    initiallyMuted.Observe(1, false, false);
    return rapid.target == 1 && idle.target == 1 && startup.target == 1 && initiallyMuted.target == 1;
}());

// Reserve the high bit of the prompt token for the reason (see MicPrompt).
constexpr UINT UnmuteAttempt = 0x80000000u;
constexpr ULONGLONG RetryQuietMs = 15000;

constexpr bool AskAfterAttempt(ULONGLONG now, ULONGLONG last, int mute, Capture before, Capture after) {
    // A simultaneous external unmute must not replace the dialog we just
    // dismissed when the last active recording ended, even with auto-mute off.
    if (before == Capture::Active && after != Capture::Active) return false;
    return mute == 1 && (!last || now - last >= RetryQuietMs);
}

static_assert(AskAfterAttempt(500, 0, 1, Capture::Idle, Capture::Idle));
static_assert(!AskAfterAttempt(510, 500, 1, Capture::Active, Capture::Active));
static_assert(!AskAfterAttempt(20000, 500, 0, Capture::Active, Capture::Active));
static_assert(AskAfterAttempt(20000, 500, 1, Capture::Active, Capture::Active));
static_assert(!AskAfterAttempt(500, 0, 1, Capture::Active, Capture::Idle));
static_assert(!AskAfterAttempt(500, 0, 1, Capture::Active, Capture::Unknown));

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
    bool volumeSubscribed = false;
    std::wstring deviceId;
    ComPtr<IAudioEndpointVolume> volume;
    ComPtr<IAudioSessionManager2> manager;
    std::vector<ComPtr<IAudioSessionControl>> controls;
    size_t tracked = 0;
    std::vector<DWORD> playbackPids;

    int mute = -1;

    Endpoint(IMMDevice& device, const std::shared_ptr<Signals>& signals, bool input = true) : sink(new Listener(signals)) {
        LPWSTR id = nullptr;
        if (SUCCEEDED(device.GetId(&id))) {
            deviceId = id;
            CoTaskMemFree(id);
        }
        Open(device, input);
    }

    void Open(IMMDevice& device, bool input) {
        IAudioEndpointVolume* v = nullptr;
        if (input && SUCCEEDED(device.Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                              reinterpret_cast<void**>(&v)))) {
            volume.reset(v);
            volumeSubscribed = SUCCEEDED(volume->RegisterControlChangeNotify(&events));
        }
        IAudioSessionManager2* m = nullptr;
        if (SUCCEEDED(device.Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(&m)))) {
            manager.reset(m);
            subscribed = SUCCEEDED(manager->RegisterSessionNotification(&events)) && ReadExisting();
        }
    }

    int ReadMute() const {
        BOOL muted = FALSE;
        return volume && SUCCEEDED(volume->GetMute(&muted)) ? !!muted : -1;
    }

    bool WriteMute(int target) {
        if (!volume) return false;
        return SetVerifiedMute(mute, target,
            [&](int state) { return SUCCEEDED(volume->SetMute(state, &muteContext)); },
            [&] { return ReadMute(); });
    }

    ~Endpoint() {
        if (manager) manager->UnregisterSessionNotification(&events);
        if (volumeSubscribed) volume->UnregisterControlChangeNotify(&events);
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

    // Shared sessions may report a creator PID rather than a unique client.
    // Keep them active without assigning them to a foreground app.
    static void CollectProcess(IAudioSessionControl& control, std::vector<DWORD>& ids, bool render) {
        DWORD pid = 0;
        IAudioSessionControl2* raw = nullptr;
        if (SUCCEEDED(control.QueryInterface(IID_PPV_ARGS(&raw)))) {
            ComPtr<IAudioSessionControl2> details(raw);
            if (render && details->IsSystemSoundsSession() == S_OK) return;
            if (details->GetProcessId(&pid) != S_OK) pid = 0;
        }
        if (std::find(ids.begin(), ids.end(), pid) == ids.end()) ids.push_back(pid);
    }

    // Microphone process names are only needed when presenting an unmute prompt.
    std::vector<DWORD> ActiveProcesses() const {
        std::vector<DWORD> ids;
        for (const auto& control : controls) {
            AudioSessionState state;
            if (SUCCEEDED(control->GetState(&state)) && state == AudioSessionStateActive)
                CollectProcess(*control, ids, false);
        }
        return ids;
    }

    Capture RefreshSessions(std::vector<DWORD>* playbackPids = nullptr) {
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
                if (state == AudioSessionStateActive) {
                    result = Capture::Active;
                    if (playbackPids) CollectProcess(**it, *playbackPids, true);
                }
                ++it;
            }
        }
        tracked = controls.size();
        return result;
    }
};

constexpr bool AllowUnmute(UINT request, UINT binding, int actual, bool mutedSinceRequest) {
    return request == binding && binding != 0 && binding != NoCommand && actual == 1 && !mutedSinceRequest;
}

static_assert(AllowUnmute(3, 3, 1, false));
static_assert(!AllowUnmute(3, 4, 1, false)); // Switched while the command was queued.
static_assert(!AllowUnmute(3, 3, -1, false));
static_assert(!AllowUnmute(3, 3, 1, true));
static_assert(StatusMute(MicStatus(Capture::Unknown, -1)) == -1);
static_assert(StatusMute(MicStatus(Capture::Active, 0, true)) == 0);
static_assert(StatusUnconfirmed(MicStatus(Capture::Idle, -1, true)));
static_assert(!StatusUnconfirmed(MicStatus(Capture::Active, 1)));
static_assert(StatusCapture(MicStatus(Capture::Active, 1)) == Capture::Active);

struct Inputs {
    std::shared_ptr<Signals> signals = std::make_shared<Signals>();
    std::vector<std::unique_ptr<Endpoint>> list;
    MicrophoneGroup group;
    std::wstring defaultId;
    bool incomplete = false;
    bool all = false;

    void Bind(IMMDeviceEnumerator& devices, bool multiple) {
        list.clear();
        defaultId.clear();
        incomplete = false;
        all = multiple;
        IMMDevice* raw = nullptr;
        if (SUCCEEDED(devices.GetDefaultAudioEndpoint(eCapture, eMultimedia, &raw))) {
            ComPtr<IMMDevice> device(raw);
            if (!all) {
                list.push_back(std::make_unique<Endpoint>(*device, signals));
                return;
            }
            LPWSTR id = nullptr;
            if (SUCCEEDED(device->GetId(&id))) {
                defaultId = id;
                CoTaskMemFree(id);
            }
        }
        if (!all) return;
        IMMDeviceCollection* collection = nullptr;
        if (FAILED(devices.EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &collection))) {
            incomplete = true;
            return;
        }
        ComPtr<IMMDeviceCollection> inputs(collection);
        UINT count = 0;
        incomplete = FAILED(inputs->GetCount(&count));
        for (UINT i = 0; i < count; ++i) {
            if (FAILED(inputs->Item(i, &raw))) {
                incomplete = true;
                continue;
            }
            ComPtr<IMMDevice> device(raw);
            list.push_back(std::make_unique<Endpoint>(*device, signals));
            if (list.back()->deviceId.empty()) incomplete = true;
        }
    }

    Capture Read(bool& outsideMute, bool& outsideUnmute) {
        Capture capture = incomplete || list.empty() ? Capture::Unknown : Capture::Idle;
        for (auto& mic : list) {
            mic->mute = mic->ReadMute();
            int unknown = -1;
            mic->events.lastMute.compare_exchange_strong(unknown, mic->mute);
            if (mic->events.externalMute.exchange(false)) {
                outsideMute = true;
                if (all) group.Remember(mic->deviceId, 0);
            }
            outsideUnmute |= mic->events.externalUnmute.exchange(false);
            auto state = mic->RefreshSessions();
            if (state == Capture::Active || capture == Capture::Idle) capture = state;
        }
        return capture;
    }

    std::vector<DWORD> ActiveProcesses() const {
        std::vector<DWORD> ids;
        for (const auto& mic : list)
            for (DWORD id : mic->ActiveProcesses())
                if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
        return ids;
    }
};

// Share two wake events across all render endpoints, just as for capture.
// Never hold the route lock while querying Core Audio.
struct Playback {
    std::shared_ptr<Signals> signals = std::make_shared<Signals>();
    std::vector<std::unique_ptr<Endpoint>> outputs;

    void Bind(IMMDeviceEnumerator& devices) {
        outputs.clear();
        IMMDeviceCollection* raw = nullptr;
        if (FAILED(devices.EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &raw))) return;
        ComPtr<IMMDeviceCollection> collection(raw);
        UINT count = 0;
        if (FAILED(collection->GetCount(&count))) return;
        for (UINT i = 0; i < count; ++i) {
            IMMDevice* item = nullptr;
            if (FAILED(collection->Item(i, &item))) continue;
            ComPtr<IMMDevice> device(item);
            auto endpoint = std::make_unique<Endpoint>(*device, signals, false);
            if (!endpoint->deviceId.empty()) outputs.push_back(std::move(endpoint));
        }
    }

    void Refresh(IMMDeviceEnumerator& devices) {
        std::wstring fallback;
        IMMDevice* raw = nullptr;
        if (SUCCEEDED(devices.GetDefaultAudioEndpoint(eRender, eConsole, &raw))) {
            ComPtr<IMMDevice> device(raw);
            LPWSTR id = nullptr;
            if (SUCCEEDED(device->GetId(&id))) {
                fallback = id;
                CoTaskMemFree(id);
            }
        }
        std::vector<PlayingOutput> active;
        for (auto& endpoint : outputs) {
            if (endpoint->events.sessionsDirty.exchange(false)) {
                endpoint->playbackPids.clear();
                endpoint->RefreshSessions(&endpoint->playbackPids);
            }
            if (!endpoint->playbackPids.empty()) active.push_back({endpoint->deviceId, endpoint->playbackPids});
        }
        std::lock_guard<std::mutex> guard(routeLock);
        playing.swap(active);
        defaultOutput.swap(fallback);
    }
};

bool Watch(HWND window, Listener& events) {
    IMMDeviceEnumerator* raw = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&raw)))) return false;
    ComPtr<IMMDeviceEnumerator> devices(raw);
    if (FAILED(devices->RegisterEndpointNotificationCallback(&events))) return false;

    Inputs inputs;
    if (!inputs.signals->refresh || !inputs.signals->reconnect) return false;
    Playback playback;
    playback.signals->playbackWindow = window;
    if (!playback.signals->refresh || !playback.signals->reconnect) return false;
    // One worker sleeps until a device, mute or session notification arrives.
    enum Signal {
        StopWorker, DevicesChanged, OutputChanged, MicChanged, MicLost,
        AutoMuteChanged, Command, SessionsChanged, OutputLost
    };
    int previousMute = -1;
    Capture previousCapture = Capture::Unknown;
    UINT binding = 0;
    UINT sequence = 0;
    ULONGLONG lastAttempt = 0;
    MasterMute master{autoMute.load() ? 1 : -1};
    std::wstring lastInput;
    bool warnedSubscription = false;
    MuteRecovery recovery;
    bool missing = false;
    bool warnedMute = false;
    DWORD wake = DevicesChanged;
    while (wake != StopWorker && wake != WAIT_FAILED) {
        const UINT oldPrompt = pendingPrompt.load();
        // Rebinding can reset previousCapture before the new inputs are read.
        const Capture lastCapture = previousCapture;
        const bool retry = wake == WAIT_TIMEOUT;
        if (retry) recovery.OnTimeout();
        if ((wake == DevicesChanged || wake == MicLost) && !recovery.Pending()) recovery.Reset();
        // Only write to inputs that still need muting. Reopen stale controls
        // on the final attempt, or sooner if Windows hasn't exposed them yet.
        if (wake == DevicesChanged || wake == MicLost ||
            (retry && (missing || inputs.list.empty() || recovery.LastAttempt()))) {
            pendingPrompt = 0;
            binding = binding == NoCommand - 1 ? 1 : binding + 1;
            const bool multiple = allMicrophones.load();
            if (!multiple || !inputs.all) previousCapture = Capture::Unknown;
            for (auto& mic : inputs.list) {
                if (mic->events.externalMute.exchange(false)) {
                    master.target = 1;
                    if (inputs.all) inputs.group.Remember(mic->deviceId, 0);
                }
            }
            if (multiple != inputs.all) {
                inputs.group.Clear();
                lastInput.clear();
            }
            inputs.Bind(*devices, multiple);
            missing = inputs.incomplete;
            for (const auto& mic : inputs.list) missing |= !mic->volumeSubscribed;
        }
        if (wake == AutoMuteChanged && autoMute.load()) {
            master.target = 1;
            pendingPrompt = 0;
            UINT stale = binding;
            requestedMute.compare_exchange_strong(stale, NoCommand);
        }
        if (retry || wake == DevicesChanged || wake == MicLost || wake == MicChanged ||
            wake == AutoMuteChanged || wake == Command) {
            bool outsideMute = false, outsideUnmute = false;
            const auto capture = inputs.Read(outsideMute, outsideUnmute);
            int mute = MicrophoneGroup::MuteState(inputs.list, inputs.incomplete);
            bool switched = false;
            if (!inputs.all && mute >= 0) {
                const auto& id = inputs.list.front()->deviceId;
                switched = !lastInput.empty() && !id.empty() && lastInput != id;
                lastInput = id;
            }
            const bool idleMute = autoMute.load() && previousCapture == Capture::Active
                                  && capture == Capture::Idle;
            if (switched) lastAttempt = 0;
            const bool attempt = outsideUnmute && (master.target == 1 || outsideMute);
            master.Observe(mute, outsideMute, idleMute);
            bool release = false;
            // Invalidate consent on a capture boundary, but not on repeated
            // attempts that are about to be corrected on this same endpoint.
            if (capture != previousCapture || mute < 0 || outsideMute) pendingPrompt = 0;
            if (wake == Command) {
                const UINT request = requestedMute.exchange(NoCommand);
                UINT answer = acceptedPrompt.exchange(0);
                if (request == 0) {
                    recovery.Reset();
                    warnedMute = false;
                }
                if (request == 0 || AllowUnmute(request, binding, mute, idleMute || outsideMute)) {
                    release = request != 0;
                    master.target = request == 0 ? 1 : 0;
                    pendingPrompt = 0;
                } else if (answer && pendingPrompt.compare_exchange_strong(answer, 0)) {
                    release = true;
                    master.target = 0;
                }
            }

            const bool applied = inputs.group.Apply(inputs.list, inputs.incomplete, inputs.all,
                                               inputs.defaultId, master.target, release);
            if (!applied && release) {
                // Consent is single-use. Retry protection only, never an unmute.
                PostMessageW(window, MuteFailed, 0, 0);
                master.target = 1;
                inputs.group.Apply(inputs.list, inputs.incomplete, inputs.all, inputs.defaultId, 1, false);
            }
            mute = MicrophoneGroup::MuteState(inputs.list, inputs.incomplete);
            const bool unconfirmed = master.target == 1 && mute != 1;
            recovery.Update(GetTickCount64(), master.target == 1, mute, missing);

            // Report the actual state during recovery. Only show a dialog if
            // the device still hasn't settled after the last automatic attempt.
            const bool failed = unconfirmed && !recovery.Pending() && (!inputs.list.empty() || inputs.incomplete);
            const bool watchFailed = missing && !recovery.Pending() && !failed;
            if (mute != 1) pendingPrompt = 0;
            if (master.target != 1 || !promptsEnabled) lastAttempt = 0;
            bool askAttempt = false;
            if (attempt && master.target == 1 && promptsEnabled) {
                const auto now = GetTickCount64();
                askAttempt = AskAfterAttempt(now, lastAttempt, mute, lastCapture, capture);
                lastAttempt = now;
            }
            if (promptsEnabled && master.target == 1 && (askAttempt || ShouldAsk(previousCapture, capture, mute))) {
                auto ids = inputs.ActiveProcesses();
                std::lock_guard<std::mutex> guard(promptLock);
                if (promptsEnabled) {
                    promptProcesses = std::move(ids);
                    sequence = sequence == UnmuteAttempt - 1 ? 1 : sequence + 1;
                    pendingPrompt = sequence | (askAttempt ? UnmuteAttempt : 0u);
                }
            }
            // A corrected unmute can leave the displayed mute state unchanged.
            if (wake != MicChanged || capture != previousCapture || mute != previousMute ||
                oldPrompt != pendingPrompt.load()) {
                previousCapture = capture;
                previousMute = mute;
                PostMessageW(window, MicChangedMessage, binding,
                             MicStatus(capture, mute, unconfirmed && !inputs.list.empty()));
            }
            if (failed && !warnedMute) PostMessageW(window, MuteFailed, 1, 0);
            if (watchFailed && !warnedSubscription) PostMessageW(window, MuteWatchFailed, 0, 0);
            warnedMute = failed || (warnedMute && unconfirmed);
            warnedSubscription = watchFailed;
        }
        if (wake == DevicesChanged || wake == OutputLost) {
            playback.Bind(*devices);
            outputRebound = true;
        }
        if (wake == DevicesChanged || wake == OutputChanged || wake == OutputLost || wake == SessionsChanged) {
            playback.Refresh(*devices);
            NotifyPlayback(window);
        }
        HANDLE signals[] = {events.stop, events.reconnect, events.refresh,
                            inputs.signals->refresh, inputs.signals->reconnect, autoMuteChanged, muteCommand,
                            playback.signals->refresh, playback.signals->reconnect};
        const DWORD timeout = recovery.Pending() ? recovery.Timeout(GetTickCount64()) : INFINITE;
        wake = WaitForMultipleObjects(ARRAYSIZE(signals), signals, FALSE, timeout);
    }
    playback.signals->playbackWindow = nullptr;
    devices->UnregisterEndpointNotificationCallback(&events);
    return wake == StopWorker;
}

DWORD WINAPI Run(void* window) {
    bool stopped = false;
    if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
        stopped = Watch(static_cast<HWND>(window), *listener);
        CoUninitialize();
    }
    if (!stopped) {
        pendingPrompt = 0;
        PostMessageW(static_cast<HWND>(window), MonitorStopped, 0, 0);
    }
    return stopped ? 0 : 1;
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

void SetMicMute(bool muted, UINT binding) {
    if (!muteCommand || !binding) return;
    requestedMute = muted ? 0 : binding;
    SetEvent(muteCommand);
}

void AcceptPrompt(UINT token) {
    if (!token || !muteCommand || token != pendingPrompt.load()) return;
    acceptedPrompt = token;
    SetEvent(muteCommand);
}

void SetUnmutePrompts(bool enabled) {
    std::lock_guard<std::mutex> guard(promptLock);
    promptsEnabled = enabled;
    if (!enabled) {
        pendingPrompt = 0;
        acceptedPrompt = 0;
        promptProcesses.clear();
    }
}

void SetAllMicrophones(bool enabled) {
    if (allMicrophones.exchange(enabled) != enabled) {
        pendingPrompt = 0;
        Reconnect();
    }
}

void SetAutoMute(bool enabled) {
    if (autoMute.exchange(enabled) != enabled && autoMuteChanged) SetEvent(autoMuteChanged);
}

void AcknowledgeChannels() {
    channelsPending = false;
}

bool AcknowledgePlayback() {
    playbackPending = false;
    return outputRebound.exchange(false);
}

std::wstring ActiveOutput(DWORD foreground, const std::wstring& current, bool& multiple, std::wstring& fallback) {
    std::lock_guard<std::mutex> guard(routeLock);
    fallback = defaultOutput;
    multiple = playing.size() > 1;
    return ChooseOutput(playing, foreground, defaultOutput, current);
}

bool Start(HWND window) {
    listener = new Listener;
    muteCommand = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    autoMuteChanged = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (autoMuteChanged && muteCommand && listener->stop && listener->reconnect && listener->refresh)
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
    if (muteCommand) CloseHandle(muteCommand);
    muteCommand = nullptr;
    if (listener) listener->Release();
    listener = nullptr;
}
}
