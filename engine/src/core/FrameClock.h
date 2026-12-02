#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace sc {

// Animation time step per frame. With vsync the display shows frames at exact multiples of the
// refresh interval, but the CPU loop wakes with several milliseconds of jitter; animating by raw
// wall-clock deltas then moves things unevenly from frame to frame (judder). This clock measures
// the real frame period (median of recent frames, snapped to a whole number of refreshes) and
// advances in whole periods, catching up only when a frame was really dropped.
//
// It is also the seam for cluster rendering: every node must animate with the same frame time.
class FrameClock {
public:
    // now: seconds (monotonic). refresh: display refresh interval in seconds (<= 0 = unknown).
    // snap: false (no vsync) returns raw deltas.
    double tick(double now, double refresh, bool snap) {
        if (last_ < 0) {
            last_ = anim_ = now;
            return 0.0;
        }
        double raw = std::min(now - last_, 0.25);
        last_ = now;
        if (!snap || refresh <= 0) return std::min(raw, 0.1);

        history_[count_++ % history_.size()] = raw;
        size_t n = std::min(count_, history_.size());
        std::array<double, kHistory> sorted = history_;
        std::nth_element(sorted.begin(), sorted.begin() + n / 2, sorted.begin() + n);
        double median = sorted[n / 2];
        double period = refresh * std::max(1.0, std::round(median / refresh));

        double behind = now - anim_;
        if (std::fabs(behind) > 6.0 * period) {  // stall or clock jump: resynchronise
            anim_ = now;
            return std::min(raw, 0.1);
        }
        double steps = std::max(1.0, std::round(behind / period));
        anim_ += steps * period;
        return steps * period;
    }

private:
    static constexpr size_t kHistory = 31;
    std::array<double, kHistory> history_{};
    size_t count_ = 0;
    double last_ = -1, anim_ = -1;
};

}  // namespace sc
