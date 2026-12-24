#pragma once

// "About matterm" (palette): which build this is, and on the desktop which daemon the
// window uses. Pure: the caller asks the daemon and passes what it said.
#include "version.h"

#include <optional>
#include <string>

namespace frontend {

struct AboutDaemon {
    enum class State {
        None,        // The programs run in the window itself (no daemon).
        Unreachable, // Wanted, but it did not answer; `error` says why.
        Running,     // `version` is what it said.
    };
    State state = State::None;
    mtd::Version version;
    std::string error;
};

// "matterm 1.3.7+5f82ff31" and, when `daemon` is given, a line about it. Shown in a dialog and
// copied as it is.
inline std::string aboutText(const mtd::Version &mine, const std::optional<AboutDaemon> &daemon) {
    std::string text = "matterm " + mtd::toString(mine);
    if (!daemon)
        return text;
    text += "\ndaemon ";
    switch (daemon->state) {
    case AboutDaemon::State::None:
        return text + "none: the programs run in this window";
    case AboutDaemon::State::Unreachable:
        return text + "not reachable" + (daemon->error.empty() ? "" : " (" + daemon->error + ")");
    case AboutDaemon::State::Running:
        break;
    }
    text += mtd::toString(daemon->version);
    if (daemon->version == mine && daemon->version.hash == mine.hash)
        return text + " (the same build)";
    switch (mtd::compatibility(mine, daemon->version)) {
    case mtd::Compatibility::Same:
        return text + " (same protocol, another build)";
    case mtd::Compatibility::DaemonOlder:
        return text + " (older; matmux --daemon-upgrade updates it)";
    case mtd::Compatibility::DaemonNewer:
        return text + " (newer than this program)";
    case mtd::Compatibility::Incompatible:
        return text + " (incompatible)";
    }
    return text;
}

} // namespace frontend
