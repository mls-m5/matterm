#pragma once

// Throwing the scroll with a finger: while the finger drags, how fast it moves; when it lifts while
// still moving, the view goes on at that speed and slows down by itself (friction), as phones do.
// A finger stopped before it lifts throws nothing; a new touch stops a throw. Pure (times in
// seconds, distances in rows; the times are when the finger moved, the events' own, not when they
// were handled: Android hands several over at once), unit-tested.

#include <cmath>
#include <deque>

namespace frontend {

class Fling {
public:
    struct Config {
        double window = 0.1;       // Movements this recent make the speed.
        double still = 0.06;       // No movement for this long before lifting: no throw.
        double minimum = 6;        // Rows a second: slower throws do not start, and end there.
        double maximum = 400;      // Rows a second at most.
        double friction = 2.8;     // Speed lost each second: speed * e^(-friction * t).
    };

    Fling() = default;
    explicit Fling(Config config)
        : config_(config) {}

    // The finger moved `rows` (as the scroll did) at time `now`.
    void moved(double rows, double now) {
        samples_.push_back({now, rows});
        while (!samples_.empty() && now - samples_.front().time > config_.window) {
            samples_.pop_front();
        }
    }

    // The finger lifted at `now`: starts a throw when it was still moving fast enough. The speed
    // is the slope of a line fitted through the recent positions (one jittery or batched sample
    // does not make a throw), and the last movement has to go the same way: a finger that rolls
    // back as it lifts after a slow drag throws nothing, rather than throwing the view back.
    void released(double now) {
        speed_ = 0;
        if (samples_.size() >= 3 && now - samples_.back().time <= config_.still &&
            samples_.back().time - samples_.front().time >= 0.02) {
            double position = 0, n = 0, st = 0, sp = 0, stt = 0, stp = 0;
            for (const auto &s : samples_) {
                position += s.rows;
                const double t = s.time - samples_.front().time;
                n += 1;
                st += t;
                sp += position;
                stt += t * t;
                stp += t * position;
            }
            const double denominator = n * stt - st * st;
            if (denominator > 1e-12) {
                speed_ = (n * stp - st * sp) / denominator;
            }
            if (std::abs(speed_) < config_.minimum || samples_.back().rows * speed_ < 0) {
                speed_ = 0;
            }
            speed_ = std::max(-config_.maximum, std::min(config_.maximum, speed_));
        }
        samples_.clear();
    }

    // A new touch, or anything else that takes the scroll: the throw ends.
    void stop() {
        speed_ = 0;
        samples_.clear();
    }

    bool active() const {
        return speed_ != 0;
    }

    // The rows to scroll for `seconds` more of the throw (0 when there is none); slows it down.
    double step(double seconds) {
        if (speed_ == 0 || seconds <= 0) {
            return 0;
        }
        seconds = std::min(seconds, 0.1); // A long pause (the app was away) is not a long throw.
        // The distance is the integral of speed * e^(-friction t) over the step.
        const double decay = std::exp(-config_.friction * seconds);
        const double rows = speed_ * (1 - decay) / config_.friction;
        speed_ *= decay;
        if (std::abs(speed_) < config_.minimum) {
            speed_ = 0;
        }
        return rows;
    }

private:
    struct Sample {
        double time, rows;
    };
    Config config_;
    std::deque<Sample> samples_;
    double speed_ = 0;
};

} // namespace frontend
