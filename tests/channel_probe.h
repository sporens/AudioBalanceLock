#pragma once
#include <initializer_list>
#include "../ui/native/channel_probe.h"
#include <cassert>

inline void TestChannelProbe() {
    using namespace ChannelProbe;
    struct Endpoint {
        float left = -10, right = -10, step = 0.5f;
        bool disconnect = false;
        bool linked = false, ignore = false, external = false;
        int writes = 0, reads = 0, failedRead = 0, failedWrite = 0;
        bool range(float& low, float& high, float& increment) {
            low = -60;
            high = 0;
            increment = step;
            return true;
        }
        bool read(float& a, float& b) {
            if (++reads == failedRead || (disconnect && writes)) return false;
            a = left;
            b = right;
            return true;
        }
        bool write(float value) {
            ++writes;
            assert(value == (writes == 1 ? -10.5f : -10.0f));
            if (writes == failedWrite) return false;
            if (ignore) return true;
            left = value;
            if (linked) right = value;
            if (external) left = right = -20;
            return true;
        }
    };
    for (bool linked : {false, true}) {
        Endpoint device;
        device.linked = linked;
        assert(Measure(device) == (linked ? Result::Linked : Result::Independent));
        assert(device.writes == 2 && device.left == -10 && device.right == -10);
    }
    for (bool linked : {false, true}) {
        Endpoint headset;
        headset.linked = linked;
        headset.disconnect = true;
        Recovery undo;
        assert(Measure(headset, &undo) == Result::Interrupted && undo.pending);
        assert(!undo.Restore(headset) && undo.pending);
        headset.disconnect = false;
        assert(undo.Restore(headset) && !undo.pending);
        assert(headset.left == -10 && headset.right == -10 && headset.writes == 2);
        assert(undo.Restore(headset) && headset.writes == 2);
    }
    Endpoint changed;
    changed.disconnect = true;
    Recovery undo;
    assert(Measure(changed, &undo) == Result::Interrupted);
    changed.disconnect = false;
    changed.left = changed.right = -30;
    assert(undo.Restore(changed) && changed.writes == 1 && changed.left == -30);
    changed = {};
    changed.disconnect = true;
    assert(Measure(changed, &undo) == Result::Interrupted);
    changed.disconnect = false;
    changed.step = 1;
    assert(undo.Restore(changed) && changed.writes == 1);

    Endpoint device;
    device.right = -11;
    assert(Measure(device) == Result::Independent && !device.writes);
    device.left = device.right = -60;
    assert(Measure(device) == Result::AtMinimum && !device.writes);
    device = {};
    device.step = 0;
    assert(Measure(device) == Result::Unknown && !device.writes);
    device = {};
    device.external = true;
    assert(Measure(device) == Result::Interrupted && device.writes == 1 && device.left == -20);
    device = {};
    device.failedRead = 2;
    device.failedWrite = 2;
    assert(Measure(device) == Result::Independent && device.left == -10 && device.writes == 3);
    device = {};
    device.failedWrite = 1;
    assert(Measure(device) == Result::Unknown && device.writes == 1);
    device = {};
    device.ignore = true;
    assert(Measure(device) == Result::Unknown && device.writes == 2);
}
