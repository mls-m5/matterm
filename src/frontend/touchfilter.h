#pragma once

// Some Android phones report a moving finger now and then far from where it is: one position
// about an eighth further from the top of the view than the ones around it, or one at the very
// edge (SDL's 0 or 1), and then the right ones again. Followed as they come, a slow scroll jumps
// back and forth by rows. This drops such a position: one that jumps much further than the finger
// has been moving is held back, and kept only when the next one agrees with it (a real fast
// move); one at the edge far from the finger is dropped at once. Pure, unit-tested with
// positions recorded on a phone (test/touchfilter_test.cpp).

#include <algorithm>
#include <cmath>
#include <optional>

namespace frontend {

class TouchFilter {
public:
    struct Config {
        double minimumJump = 40; // Window units: steps up to this always count.
        double jumpFactor = 4;   // A step this many times the recent ones is a jump.
    };

    TouchFilter() = default;
    explicit TouchFilter(Config config)
        : config_(config) {}

    void down(double y) {
        last_ = y;
        held_.reset();
        step_ = 0;
    }

    // The finger moved to `y`; `atEdge`: SDL put it at the edge of the view (0 or 1). The
    // position to use, or nothing when this one is dropped (or held back for now).
    std::optional<double> move(double y, bool atEdge) {
        const double limit = std::max(config_.minimumJump, config_.jumpFactor * step_);
        if (held_) {
            const double held = *held_, jump = held - last_, next = y - held;
            held_.reset();
            // It goes on from there the same way, about as fast: a real fast move. (A wrong one
            // is followed by a step back.)
            if (std::abs(next) <= limit || (next * jump > 0 && std::abs(next) <= 1.5 * std::abs(jump))) {
                last_ = held;
                return accept(y);
            }
        }
        if (std::abs(y - last_) <= limit) {
            return accept(y);
        }
        if (!atEdge) {
            held_ = y;
        }
        return std::nullopt;
    }

private:
    double accept(double y) {
        step_ = 0.7 * step_ + 0.3 * std::abs(y - last_);
        last_ = y;
        return y;
    }

    Config config_;
    double last_ = 0;
    double step_ = 0; // The recent steps' size, smoothed.
    std::optional<double> held_;
};

} // namespace frontend
