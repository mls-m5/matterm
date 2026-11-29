#pragma once

// Which daemon to talk to (src/daemon/version.h, src/daemon/socketpath.h,
// docs/REMOTE_DAEMON.md "Versions and several daemons"). A daemon is identified
// by its socket and several can run side by side. Without --daemon-socket the
// compatible ones in the socket folder are the candidates: one is used, of
// several the newest (after a question), and if none is compatible a new daemon
// is offered, on a socket named after its version, next to the old ones (they
// keep their terminals). With --daemon-socket that daemon is used, or the offer
// is made next to it. The tools are injected so that tests need no daemon.
#include "daemonclient.h"
#include "socketpath.h"

#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace frontend {

struct DaemonChoiceTools {
    // The sockets in the default folder, newest version first
    // (mtd::daemonSocketsIn).
    std::function<std::vector<std::string>()> list;
    std::function<std::optional<DaemonInfo>(const std::string &socket)> probe;
    // Starts a daemon on exactly this socket (empty: done, else the reason).
    std::function<std::string(const std::string &socket)> start;
    // A yes/no question to the user; false when nobody can answer.
    std::function<bool(const std::string &question)> ask;
    // Starts our daemon on `socket`, taking over the terminals of the daemon on
    // `from` (docs/tasks/daemon-handover.md): empty when done, else the reason.
    // Unset: never (another computer, where the ssh side does it).
    std::function<std::string(const std::string &from, const std::string &socket)> takeOver;
    // The socket a new daemon of this build gets when none is chosen.
    std::string newSocket;
    // This program's version (tests pretend another).
    mtd::Version mine = mtd::ownVersion();
};

struct DaemonChoice {
    std::string socket; // To connect to; empty when `error` is set.
    std::string
        note; // Worth showing (compatible, but not identical); may be empty.
    std::string error; // Why no daemon could be chosen.
};

inline std::string describeVersions(const mtd::Version &daemon) {
    return "the daemon runs control version " + mtd::toString(daemon) +
           ", this program speaks " + mtd::toString(mtd::ownVersion());
}

inline std::string terminalsOf(const DaemonInfo &info) {
    return info.status ? std::to_string(info.status->sessions) + " terminals"
                       : std::string("its terminals");
}

struct DaemonChoiceRequest {
    std::string
        socket; // --daemon-socket; empty: choose among the daemons found.
    bool offerNew = true;     // False where a second daemon cannot be offered
                              // (another computer).
    bool startMissing = true; // Start a daemon when none runs.
};

namespace detail {
inline bool older(const DaemonInfo &a,
                  const DaemonInfo &b) { // a is older than b
    return std::tie(a.version.format, a.version.breaking, a.version.additive) <
           std::tie(b.version.format, b.version.breaking, b.version.additive);
}

inline DaemonChoice startNew(const std::string &socket,
                             const std::string &incompatibleNote,
                             const DaemonChoiceRequest &request,
                             const DaemonChoiceTools &tools) {
    DaemonChoice choice;
    if (!request.startMissing) {
        choice.socket =
            socket; // Nothing started; the caller says "not running".
        return choice;
    }
    if (!incompatibleNote.empty() && !request.offerNew) {
        choice.error = incompatibleNote;
        return choice;
    }
    if (!incompatibleNote.empty() &&
        (!tools.ask ||
         !tools.ask(incompatibleNote + " Start a new daemon next to it (" +
                    socket + ")?"))) {
        choice.error = incompatibleNote + " Not starting a new daemon.";
        return choice;
    }
    if (auto error = tools.start(socket); !error.empty()) {
        choice.error = "cannot start a new daemon on " + socket + ": " + error;
        return choice;
    }
    choice.socket = socket;
    if (!incompatibleNote.empty()) {
        choice.note =
            "started a new daemon on " + socket + " next to the old one";
    }
    return choice;
}
} // namespace detail

namespace detail {
inline bool olderThan(const mtd::Version &a, const mtd::Version &b) {
    return std::tie(a.format, a.breaking, a.additive) < std::tie(b.format, b.breaking, b.additive);
}
// A daemon newer than this program: it may work (compatible, with a
// complaint) or not at all (refused: a newer program is needed; a second, older
// daemon next to it would only split the terminals).
inline std::optional<DaemonChoice> newerDaemon(const std::string &socket, const DaemonInfo &info,
                                               const mtd::Version &mine) {
    if (!olderThan(mine, info.version))
        return std::nullopt;
    DaemonChoice choice;
    if (mtd::compatibility(mine, info.version) == mtd::Compatibility::Incompatible) {
        choice.error = "the daemon on " + socket + " is " + mtd::toString(info.version) +
                       ", newer than this program (" + mtd::toString(mine) +
                       "), and they cannot work together: use a newer matterm or matmux";
        return choice;
    }
    choice.socket = socket;
    choice.note = "this program (" + mtd::toString(mine) + ") is older than the daemon on " + socket +
                  " (" + mtd::toString(info.version) + "); it works, but update it";
    return choice;
}
// An older daemon that can hand over gives its terminals to ours. Nullopt when
// it cannot (or there is no way to start ours): then as before.
inline std::optional<DaemonChoice> upgrade(const std::string &socket, const DaemonInfo &info,
                                           const std::string &newSocket, const DaemonChoiceTools &tools,
                                           std::string &failed) {
    const auto &mine = tools.mine;
    if (!tools.takeOver || !olderThan(info.version, mine) || !mtd::canHandOver(info.version))
        return std::nullopt;
    if (auto error = tools.takeOver(socket, newSocket); !error.empty()) {
        failed = "could not upgrade the daemon on " + socket + ": " + error;
        return std::nullopt;
    }
    DaemonChoice choice;
    choice.socket = newSocket;
    choice.note = "upgraded the daemon from " + mtd::toString(info.version) + " to " + mtd::toString(mine) +
                  "; its " + terminalsOf(info) + " keep running";
    return choice;
}
inline DaemonChoice withNote(DaemonChoice choice, const std::string &failed) {
    if (!failed.empty())
        choice.note = choice.note.empty() ? failed : failed + "; " + choice.note;
    return choice;
}
} // namespace detail

inline DaemonChoice chooseDaemon(const DaemonChoiceRequest &request,
                                 const DaemonChoiceTools &tools) {
    DaemonChoice choice;
    const auto mine = tools.mine;
    std::string failed; // An upgrade that did not work, for the note.
    const std::string stopHint =
        " The old one keeps running; 'matterm --daemon-list' shows the daemons "
        "and 'matterm --daemon-stop' ends one.";
    const auto note = [&](const DaemonInfo &info, const std::string &socket) {
        return "the daemon on " + socket + " is " +
               mtd::toString(info.version) + ", this program " +
               mtd::toString(mine) + " (compatible)";
    };

    if (!request.socket.empty()) {
        const auto info = tools.probe(request.socket);
        if (!info) {
            return detail::startNew(request.socket, {}, request, tools);
        }
        if (auto newer = detail::newerDaemon(request.socket, *info, mine))
            return *newer;
        if (auto up = detail::upgrade(
                request.socket, *info,
                mtd::versionedSiblingSocket(request.socket, mine.format, mine.breaking, mine.additive),
                tools, failed)) {
            up->socket = request.socket; // It answers there too, now ours.
            return *up;
        }
        const auto relation = mtd::compatibility(mine, info->version);
        if (relation == mtd::Compatibility::Same) {
            choice.socket = request.socket;
        }
        else if (relation != mtd::Compatibility::Incompatible) {
            choice.socket = request.socket;
            choice.note = note(*info, request.socket);
            choice = detail::withNote(choice, failed);
        }
        else {
            const std::string sibling = mtd::versionedSiblingSocket(
                request.socket, mine.format, mine.breaking, mine.additive);
            if (const auto other = tools.probe(sibling);
                other && mtd::compatibility(mine, other->version) !=
                             mtd::Compatibility::Incompatible) {
                choice.socket = sibling;
                choice.note =
                    "the daemon on " + request.socket + " is " +
                    mtd::toString(info->version) +
                    " and cannot work with this program; using the one on " +
                    sibling;
                return choice;
            }
            return detail::startNew(
                sibling,
                describeVersions(info->version) +
                    ", and they cannot work together. It runs " +
                    terminalsOf(*info) + "." + stopHint,
                request,
                tools);
        }
        return choice;
    }

    std::vector<std::pair<std::string, DaemonInfo>> compatible, incompatible;
    for (const auto &socket : tools.list()) {
        if (const auto info = tools.probe(socket)) {
            (mtd::compatibility(mine, info->version) ==
                     mtd::Compatibility::Incompatible
                 ? incompatible
                 : compatible)
                .emplace_back(socket, *info);
        }
    }
    // The newest daemon decides: newer than us (complain or refuse), or older
    // and able to hand over (upgraded, its terminals keep running).
    {
        std::vector<std::pair<std::string, DaemonInfo>> all = compatible;
        all.insert(all.end(), incompatible.begin(), incompatible.end());
        if (!all.empty()) {
            const auto newest = std::max_element(all.begin(), all.end(), [](const auto &a, const auto &b) {
                return detail::older(a.second, b.second);
            });
            if (auto newer = detail::newerDaemon(newest->first, newest->second, mine))
                return *newer;
            if (auto up = detail::upgrade(newest->first, newest->second, tools.newSocket, tools, failed))
                return *up;
        }
    }
    if (compatible.empty()) {
        std::string why;
        if (!incompatible.empty()) {
            const auto &old = incompatible.front();
            why = describeVersions(old.second.version) +
                  ", and they cannot work together (" + old.first + " runs " +
                  terminalsOf(old.second) + ")." + stopHint;
        }
        return detail::startNew(tools.newSocket, why, request, tools);
    }
    std::stable_sort(
        compatible.begin(), compatible.end(), [](const auto &a, const auto &b) {
            return detail::older(b.second, a.second);
        });
    const auto &best = compatible.front();
    choice.socket = best.first;
    if (mtd::compatibility(mine, best.second.version) !=
        mtd::Compatibility::Same) {
        choice.note = note(best.second, best.first);
    }
    choice = detail::withNote(choice, failed);
    if (compatible.size() > 1) {
        std::string list;
        for (const auto &c : compatible) {
            list += "\n  " + c.first + " (" + mtd::toString(c.second.version) +
                    ", " + terminalsOf(c.second) + ")";
        }
        if (!tools.ask || !tools.ask("Several daemons fit:" + list +
                                     "\nUse the newest, " + best.first + "?")) {
            choice.socket.clear();
            choice.note.clear();
            choice.error = "several daemons fit:" + list +
                           "\nname the one to use with --daemon-socket";
        }
    }
    return choice;
}

} // namespace frontend
