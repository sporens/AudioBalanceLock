#pragma once

#include <map>
#include <string>

// The driver can accept a request without applying it, or another client
// can change it immediately. Only the readback can confirm the tray state.
template<class Write, class Read>
bool SetVerifiedMute(int& actual, int target, Write write, Read read) {
    const bool accepted = write(target);
    actual = read();
    return accepted && actual == target;
}

// One snapshot per master mute cycle. Keep disconnected IDs until the cycle
// ends so reconnecting a device cannot replace its original state.
class MicrophoneGroup {
    std::map<std::wstring, bool> restoreLive;
public:
    void Remember(const std::wstring& id, int muted) {
        if (muted >= 0) restoreLive.emplace(id, muted == 0);
    }

    bool CanRestore(const std::wstring& id) const {
        auto it = restoreLive.find(id);
        return it != restoreLive.end() && it->second;
    }

    bool HasLiveInput() const {
        for (const auto& entry : restoreLive)
            if (entry.second) return true;
        return false;
    }

    void Clear() { restoreLive.clear(); }

    // A live input always takes precedence. Never display a slash unless
    // every requested endpoint is known to be muted.
    template<class Devices>
    static int MuteState(const Devices& list, bool incomplete) {
        int result = incomplete || list.empty() ? -1 : 1;
        for (const auto& mic : list) {
            if (mic->mute == 0) return 0;
            if (mic->mute < 0) result = -1;
        }
        return result;
    }

    template<class Devices>
    bool Apply(const Devices& list, bool incomplete, bool all, const std::wstring& defaultId,
               int target, bool release) {
        // An unlocked state never writes to a device. Only a fresh user command
        // may restore microphones, in both default-only and all-input modes.
        if (target < 0 || (!target && !release)) return true;
        // At startup Windows may already have every input muted. With no
        // previous live input, explicit consent opens only the default.
        const bool fallback = all && release && !HasLiveInput();
        bool ok = !incomplete;
        bool selected = false;
        for (auto& mic : list) {
            // If a read failed, still attempt to close an input. Never open
            // one whose previous state is unknown.
            if (mic->mute < 0 && !target) {
                ok = false;
                continue;
            }
            if (all && target) Remember(mic->deviceId, mic->mute);
            if (all && !target && (fallback ? defaultId.empty() || mic->deviceId != defaultId
                                           : !CanRestore(mic->deviceId))) continue;
            selected = true;
            if (mic->mute == target) continue;
            if (!mic->WriteMute(target)) ok = false;
        }
        if (all && release && selected && ok) Clear();
        return ok && (!release || selected);
    }
};
