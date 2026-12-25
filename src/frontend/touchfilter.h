#pragma once

// Some Android phones report a moving finger now and then far from where it is: positions about
// an eighth further from the top of the view than the true ones (one, two in a row, or every other
// one for a while), now and then one much nearer the top, or one at the very edge (SDL's 0 or 1).
// Followed as they come, a scroll jumps back and forth. The finger is followed instead through
// the lowest of its three newest positions, each carried forward by the finger's speed since it
// came (so that nothing lags): the too-far ones never win as long as one of the three is true.
// One much nearer the top than the finger can be counts only when the next agrees; one at the edge
// far from the finger not at all. Pure, unit-tested with positions recorded on a phone
// (test/touchfilter_test.cpp).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>

namespace frontend {

class TouchFilter {
public:
    static constexpr std::size_t kNewest = 3;
    static constexpr double kMinimumJump = 40; // Window units.

    void down(double y) {
        count_ = 0;
        add(y);
        shown_ = y;
        velocity_ = 0;
        lowHeld_ = false;
        offset_ = 0;
        started_ = false;
    }

    // The finger moved to `y`; `atEdge`: SDL put it at the edge of the view (0 or 1). The
    // position to follow now, or nothing when it did not change.
    std::optional<double> move(double y, bool atEdge) {
        if (atEdge && std::abs(y - (shown_ - offset_)) > kMinimumJump) {
            return std::nullopt;
        }
        const double limit = std::max(kMinimumJump, 4 * std::abs(velocity_));
        if (y < shown_ - offset_ + velocity_ - limit && !lowHeld_) {
            lowHeld_ = true; // Much nearer the top than it can be: counts if the next agrees.
            return std::nullopt;
        }
        lowHeld_ = false;
        add(y);
        // The speed, from this step when it is not itself one of the jumps.
        if (count_ >= 2) {
            const double step = y - recent_[(count_ - 2) % kNewest];
            if (std::abs(step - velocity_) <= std::max(20.0, std::abs(velocity_))) {
                velocity_ = 0.5 * velocity_ + 0.5 * step;
            }
        }
        // The lowest of the newest positions, each carried forward to now.
        const std::size_t n = std::min(count_, kNewest);
        double now = recent_[(count_ - 1) % kNewest];
        for (std::size_t age = 1; age < n; ++age) {
            now = std::min(now, recent_[(count_ - 1 - age) % kNewest] + velocity_ * double(age));
        }
        // The position put down may be wrong too (the same fault): the first one followed is where
        // the touch begins, so that putting it right moves no view. (A drag loses its first small
        // step, less than the slack before a touch scrolls.)
        if (!started_) {
            started_ = true;
            offset_ = shown_ - now;
        }
        now += offset_;
        if (now == shown_) {
            return std::nullopt;
        }
        shown_ = now;
        return now;
    }

private:
    void add(double y) {
        recent_[count_ % kNewest] = y;
        ++count_;
    }

    std::array<double, kNewest> recent_{};
    std::size_t count_ = 0;
    double shown_ = 0;
    double velocity_ = 0; // Window units per position, smoothed.
    bool lowHeld_ = false;
    double offset_ = 0;    // Where the touch began was wrong by this much.
    bool started_ = false; // A position was followed since the touch began.
};

} // namespace frontend
