#pragma once

#include <algorithm>

// Match the Balance slider. Keep sub-notch movement for precision wheels
// within the same hover, including direction reversals.
struct BalanceWheel {
    int remainder = 0;

    int Steps(short delta) {
        remainder += delta;
        const int steps = remainder / 120;
        remainder %= 120;
        return steps;
    }

    static int Move(int position, int steps) {
        return std::clamp(position + steps * 5, -100, 100);
    }
};
