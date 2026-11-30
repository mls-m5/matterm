#pragma once

// "Forward port...": a TCP port on the computer of a --daemon-host window made
// reachable here, so that a browser on this computer can open a server that
// runs there (http://localhost:PORT). The window's ssh connection does the work
// (SshTunnel::addPortForward, `ssh -O forward`); this file is what the palette
// needs: the entries, reading what the owner typed, finding a free port here.
// The forward listens on 127.0.0.1 only: other computers cannot use it.
#include "commandregistry.h"
#include "ui/dialogs.h"

#include <arpa/inet.h>
#include <cstdint>
#include <netinet/in.h>
#include <optional>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

namespace frontend {

namespace portaction {
inline constexpr const char *forward = "port.forward";    // The prompt, then "...:<text>".
inline constexpr const char *stop = "port.forward.stop";  // The list, then "...:<local port>".
} // namespace portaction

struct PortForward {
    int local = 0;  // On this computer, 127.0.0.1.
    int remote = 0; // On the other computer, localhost.
    bool operator==(const PortForward &o) const { return local == o.local && remote == o.remote; }
};

// What the owner typed: "PORT" (the same port here, or the next free one) or
// "LOCAL:REMOTE". `localGiven` says whether the local port was asked for.
struct PortRequest {
    int local = 0;
    int remote = 0;
    bool localGiven = false;
};

namespace portdetail {
inline std::optional<int> port(std::string text) {
    while (!text.empty() && text.front() == ' ')
        text.erase(text.begin());
    while (!text.empty() && text.back() == ' ')
        text.pop_back();
    if (text.empty() || text.size() > 5)
        return std::nullopt;
    int value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9')
            return std::nullopt;
        value = value * 10 + (c - '0');
    }
    if (value < 1 || value > 65535)
        return std::nullopt;
    return value;
}
} // namespace portdetail

inline std::optional<PortRequest> parsePortRequest(const std::string &text) {
    const auto colon = text.find(':');
    if (colon == std::string::npos) {
        const auto p = portdetail::port(text);
        if (!p)
            return std::nullopt;
        return PortRequest{*p, *p, false};
    }
    const auto local = portdetail::port(text.substr(0, colon));
    const auto remote = portdetail::port(text.substr(colon + 1));
    if (!local || !remote)
        return std::nullopt;
    return PortRequest{*local, *remote, true};
}

// True when nothing listens on 127.0.0.1:port here (a bind succeeds). With SO_REUSEADDR, as ssh
// binds its forwards: connections that just ended (TIME_WAIT) do not make a port busy.
inline bool localPortFree(int port) {
    const int s = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (s < 0)
        return false;
    const int one = 1;
    ::setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(std::uint16_t(port));
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const bool free = ::bind(s, reinterpret_cast<sockaddr *>(&a), sizeof a) == 0;
    ::close(s);
    return free;
}

// The first free port from `from` on (at most `tries` of them); nullopt when
// none is. `isFree` is replaceable for tests.
template <typename IsFree>
std::optional<int> firstFreePort(int from, IsFree isFree, int tries = 20) {
    for (int p = from; p <= 65535 && p < from + tries; ++p)
        if (isFree(p))
            return p;
    return std::nullopt;
}
inline std::optional<int> firstFreePort(int from) {
    return firstFreePort(from, localPortFree);
}

// What ssh is given after -L.
inline std::string forwardSpec(const PortForward &f) {
    return "127.0.0.1:" + std::to_string(f.local) + ":localhost:" + std::to_string(f.remote);
}

// The line that tells the owner where the forward is.
inline std::string describeForward(const PortForward &f, const std::string &host) {
    return "http://localhost:" + std::to_string(f.local) + " reaches port " +
           std::to_string(f.remote) + " on " + host;
}

// Palette entries of a --daemon-host window; none for a local daemon.
inline std::vector<CommandEntry> portForwardEntries(bool remote, std::size_t open) {
    std::vector<CommandEntry> out;
    if (!remote)
        return out;
    out.push_back({portaction::forward,
                   "Forward port...",
                   "Reach a port of the other computer from this one (localhost)",
                   std::nullopt,
                   {},
                   {}});
    if (open > 0)
        out.push_back({portaction::stop,
                       "Stop forwarding port...",
                       "Close a port forwarded from the other computer",
                       std::nullopt,
                       {},
                       {}});
    return out;
}

inline std::vector<ui::PickList::Item> portForwardItems(const std::vector<PortForward> &open,
                                                        const std::string &host) {
    std::vector<ui::PickList::Item> items;
    for (const auto &f : open)
        items.push_back({"localhost:" + std::to_string(f.local),
                         "port " + std::to_string(f.remote) + " on " + host,
                         std::string(portaction::stop) + ":" + std::to_string(f.local)});
    return items;
}

} // namespace frontend
