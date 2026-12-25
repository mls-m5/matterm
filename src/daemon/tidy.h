#pragma once

// What `matterm-daemon --ensure --take-over` does with the daemons already running (the phone app
// and matmux --daemon-host start the daemon so): one daemon of this version is left, serving every
// terminal there was.
//
// - An older daemon that can hand over (1.3.6 on) gives its terminals to the daemon that starts,
//   and so does one of this very version when older ones are to be gathered into it.
// - An older daemon without terminals and without clients is stopped.
// - An older daemon that cannot hand over and has terminals is left (ending them is the owner's
//   choice: matmux --daemon-stop); when it is the only one with this breaking version, it is used
//   as it is. Everything is left when a newer daemon is there already.
//
// Pure: the daemons are given as seen (probed), unit-tested in test/daemontidy_test.cpp.

#include "version.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <tuple>
#include <vector>

namespace mtd {

struct DaemonSeen {
    std::string socket;
    Version version;
    std::uint32_t pid = 0; // 0: unknown.
    std::uint32_t sessions = 0;
    std::uint32_t clients = 0;
};

struct TidyPlan {
    std::string use;                        // A daemon to use as it is (nothing started), or empty.
    std::string takeOverFrom;               // Else the new daemon takes this one's terminals,
    std::vector<std::string> alsoTakeOver;  // and these.
    std::vector<std::string> stop;          // Old and empty: stopped.
    std::vector<DaemonSeen> left;           // Old with terminals that cannot be gathered.
};

inline TidyPlan planTidy(std::vector<DaemonSeen> seen, const Version &mine) {
    const auto key = [](const Version &v) { return std::make_tuple(v.format, v.breaking, v.additive); };
    // One daemon serving several sockets (it took others over) counts once: the same process
    // telling the same version.
    std::vector<DaemonSeen> daemons;
    for (auto &d : seen) {
        const bool again = d.pid != 0 && std::any_of(daemons.begin(), daemons.end(), [&](const DaemonSeen &o) {
                               return o.pid == d.pid && key(o.version) == key(d.version);
                           });
        if (!again) {
            daemons.push_back(std::move(d));
        }
    }
    std::sort(daemons.begin(), daemons.end(),
              [&](const DaemonSeen &a, const DaemonSeen &b) { return key(a.version) > key(b.version); });

    TidyPlan plan;
    const DaemonSeen *current = nullptr; // The newest of this format and breaking, not older.
    std::vector<const DaemonSeen *> gather;
    for (const auto &d : daemons) {
        const bool older = key(d.version) < key(mine);
        if (!older) {
            if (!current && compatibility(mine, d.version) != Compatibility::Incompatible) {
                current = &d;
            }
            continue; // Newer ones, and other breaking versions above ours, are not ours to touch.
        }
        if (d.sessions == 0 && d.clients == 0) {
            plan.stop.push_back(d.socket);
        }
        else if (canHandOver(d.version)) {
            gather.push_back(&d);
        }
        else if (d.sessions > 0) {
            plan.left.push_back(d);
        }
    }
    if (gather.empty()) {
        if (current) {
            plan.use = current->socket;
        }
        else {
            // Only one too old to hand over has the terminals: used as it is, as before 1.3.6
            // (a new daemon beside it would not show them).
            for (const auto &d : plan.left) {
                if (compatibility(mine, d.version) != Compatibility::Incompatible) {
                    plan.use = d.socket;
                    break;
                }
            }
        }
        return plan;
    }
    if (current && key(current->version) > key(mine)) {
        // A newer daemon serves already: this older program does not gather into it.
        plan.use = current->socket;
        for (const auto *d : gather) {
            plan.left.push_back(*d);
        }
        return plan;
    }
    if (current) {
        plan.takeOverFrom = current->socket; // Of this version: it and the old ones into one.
    }
    for (const auto *d : gather) {
        if (plan.takeOverFrom.empty()) {
            plan.takeOverFrom = d->socket;
        }
        else {
            plan.alsoTakeOver.push_back(d->socket);
        }
    }
    return plan;
}

} // namespace mtd
