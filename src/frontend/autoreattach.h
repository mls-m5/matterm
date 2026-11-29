#pragma once

// A lost connection to the daemon is tried again by itself a few times before
// the user is asked: a daemon that handed its terminals over to a newer one
// (docs/tasks/daemon-handover.md) lets its clients go, and the socket answers
// again at once; a short break of any kind heals the same way. Pure: the
// caller says when the connection is down and what time it is.
#include <cstdint>
#include <optional>

namespace frontend {

class AutoReattach {
public:
    static constexpr std::int64_t kAfterMs[] = {150, 500, 1500, 3000};
    static constexpr int kTries = 4;

    // `lost`: the connection is down now (not taken over, not ended). True
    // when it is time to attach again.
    bool due(bool lost, std::int64_t nowMs) {
        if (!lost) {
            lostAt_.reset();
            return false;
        }
        if (!lostAt_) {
            lostAt_ = nowMs;
            tries_ = 0;
        }
        if (tries_ >= kTries || nowMs - *lostAt_ < kAfterMs[tries_])
            return false;
        ++tries_;
        return true;
    }
    // All tries are used up while it is still down: ask the user.
    bool gaveUp() const { return lostAt_ && tries_ >= kTries; }
    // When the next try is due (for a loop that sleeps), if one is.
    std::optional<std::int64_t> nextAt() const {
        if (!lostAt_ || tries_ >= kTries)
            return std::nullopt;
        return *lostAt_ + kAfterMs[tries_];
    }

private:
    std::optional<std::int64_t> lostAt_;
    int tries_ = 0;
};

} // namespace frontend
