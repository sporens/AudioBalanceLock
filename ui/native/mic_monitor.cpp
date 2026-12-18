#include "mic_monitor.h"
#include "com_ptr.h"
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <audiopolicy.h>
#include <atomic>
#include <new>
#include <vector>

namespace MicMonitor {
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
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { SetEvent(reconnect); return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { SetEvent(reconnect); return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { SetEvent(reconnect); return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA) override { SetEvent(refresh); return S_OK; }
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

struct Endpoint {
    // Keep each endpoint's pending sessions separate across device switches.
    Listener& events;
    bool subscribed = false;
    ComPtr<IAudioEndpointVolume> volume;
    ComPtr<IAudioSessionManager2> manager;
    std::vector<ComPtr<IAudioSessionControl>> controls;

    Endpoint(IMMDeviceEnumerator& devices, Listener& sink) : events(sink) {
        IMMDevice* raw = nullptr;
        if (FAILED(devices.GetDefaultAudioEndpoint(eCapture, eMultimedia, &raw))) return;
        ComPtr<IMMDevice> mic(raw);
        IAudioEndpointVolume* v = nullptr;
        if (SUCCEEDED(mic->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(&v)))) {
            volume.reset(v);
            volume->RegisterControlChangeNotify(&events);
        }
        IAudioSessionManager2* m = nullptr;
        if (SUCCEEDED(mic->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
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

    Capture ReadCapture() {
        size_t existing = tracked;
        events.Drain(&controls);
        for (size_t i = existing; i < controls.size();) {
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
            if (FAILED((*it)->GetState(&state)) || state == AudioSessionStateExpired) {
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
    size_t tracked = 0;
};

void Watch(HWND window, Listener& events) {
    IMMDeviceEnumerator* raw = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&raw)))) return;
    ComPtr<IMMDeviceEnumerator> devices(raw);
    devices->RegisterEndpointNotificationCallback(&events);

    DWORD wake;
    do {
        std::unique_ptr<Listener, void(*)(Listener*)> sink(new Listener, [](Listener* p) { p->Release(); });
        if (!sink->refresh || !sink->reconnect) break;
        HANDLE signals[] = {events.stop, events.reconnect, sink->refresh, sink->reconnect};
        Endpoint endpoint(*devices, *sink);
        do {
            const auto capture = endpoint.ReadCapture();
            BOOL muted = FALSE;
            int mute = endpoint.volume && SUCCEEDED(endpoint.volume->GetMute(&muted)) ? !!muted : -1;
            PostMessageW(window, Changed, static_cast<WPARAM>(capture), mute);
            wake = WaitForMultipleObjects(4, signals, FALSE, INFINITE);
        } while (wake == WAIT_OBJECT_0 + 2);
    } while (wake == WAIT_OBJECT_0 + 1 || wake == WAIT_OBJECT_0 + 3);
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

bool Start(HWND window) {
    listener = new Listener;
    if (listener->stop && listener->reconnect && listener->refresh)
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
    if (listener) listener->Release();
    listener = nullptr;
}
}
