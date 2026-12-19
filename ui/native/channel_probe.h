#pragma once

#include <cmath>

namespace ChannelProbe {
enum class Result { Unknown, Independent, Linked, Interrupted, AtMinimum };

// The device adapter supplies decibels. Keep this transaction synchronous and
// short. Only channel zero is ever written, including when undoing the test.
template<class Device>
Result Measure(Device& device) {
    float minimum, maximum, step, left, right;
    if (!device.range(minimum, maximum, step) || !std::isfinite(minimum)
        || !std::isfinite(maximum) || !std::isfinite(step) || step <= 0 || maximum <= minimum
        || !device.read(left, right) || !std::isfinite(left) || !std::isfinite(right)
        || left < minimum || left > maximum || right < minimum || right > maximum)
        return Result::Unknown;
    const auto same = [step](float a, float b) { return std::fabs(a - b) <= step * 0.05f; };
    if (!same(left, right)) return Result::Independent;
    if (same(left, minimum)) return Result::AtMinimum;
    const float lower = left - step;
    if (lower < minimum || lower == left || !device.write(lower)) return Result::Unknown;

    float afterLeft, afterRight;
    // Retry a transient read failure before deciding it is unsafe to restore.
    if (!device.read(afterLeft, afterRight) && !device.read(afterLeft, afterRight))
        return Result::Interrupted;
    const bool unchanged = same(afterLeft, left) && same(afterRight, right);
    const bool linked = same(afterRight, lower);
    // An unrelated volume change must not be overwritten with our snapshot.
    if (!unchanged && (!same(afterLeft, lower) || (!linked && !same(afterRight, right))))
        return Result::Interrupted;

    // Even a stale first read needs a compensating write for asynchronous drivers.
    if (!device.write(left) && !device.write(left)) return Result::Interrupted;
    if (!device.read(afterLeft, afterRight) || !same(afterLeft, left) || !same(afterRight, right))
        return Result::Interrupted;
    if (unchanged) return Result::Unknown;
    return linked ? Result::Linked : Result::Independent;
}
}
