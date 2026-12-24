#pragma once

// The computers the phone app connects to, saved as one line each in a small text file in the
// app's own storage: fields separated by tabs, after a version word. Pure, unit-tested.
//   matterm-computer-2 <name> <host> <port> <user> <jump> <mode> <forwards>
// (version 1 had no forwards.)

#include "punycode.h"
#include "sshhost.h"

#include <charconv>
#include <optional>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace mobile {

// A port forwarded through the connection, as ssh's -L and -R:
//   L 8080:localhost:80   the phone's 127.0.0.1:8080 reaches localhost:80 as the computer sees it
//   R 9000:localhost:8000 the computer's port 9000 reaches localhost:8000 as the phone sees it
struct Forward {
    bool remote = false;
    int listen = 0;   // The port listened on (the phone's for L, the computer's for R).
    std::string host; // Where connections go, from the other side.
    int port = 0;
};

inline bool validForwardHost(std::string_view host) {
    if (host.empty() || host.size() > 255 || host.front() == '-') {
        return false;
    }
    for (const char c : host) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                        c == '.' || c == '-' || c == '_' || c == ':';
        if (!ok) {
            return false;
        }
    }
    return true;
}

// "L8080:localhost:80" (a space after the letter is allowed); nothing for anything else.
inline std::optional<Forward> parseForward(std::string_view text) {
    if (text.size() < 2 || (text[0] != 'L' && text[0] != 'R' && text[0] != 'l' && text[0] != 'r')) {
        return std::nullopt;
    }
    Forward f;
    f.remote = text[0] == 'R' || text[0] == 'r';
    text.remove_prefix(1);
    while (!text.empty() && text.front() == ' ') {
        text.remove_prefix(1);
    }
    const auto first = text.find(':');
    const auto last = text.rfind(':');
    if (first == std::string_view::npos || last == first) {
        return std::nullopt;
    }
    const auto number = [](std::string_view digits, int &out) {
        const auto end = digits.data() + digits.size();
        return !digits.empty() && std::from_chars(digits.data(), end, out).ptr == end && out >= 1 &&
               out <= 65535;
    };
    f.host = std::string(text.substr(first + 1, last - first - 1));
    if (!number(text.substr(0, first), f.listen) || !number(text.substr(last + 1), f.port) ||
        !validForwardHost(f.host)) {
        return std::nullopt;
    }
    return f;
}

inline std::string formatForward(const Forward &f) {
    return std::string(f.remote ? "R" : "L") + std::to_string(f.listen) + ":" + f.host + ":" +
           std::to_string(f.port);
}

// Forwards separated by spaces or commas; nothing when one of them is not one.
inline std::optional<std::vector<Forward>> parseForwards(std::string_view text) {
    std::vector<Forward> out;
    std::size_t at = 0;
    while (at < text.size()) {
        if (text[at] == ' ' || text[at] == ',') {
            ++at;
            continue;
        }
        // A letter alone ("L 8080:...") belongs to the next word.
        std::size_t end = at + 1;
        while (end < text.size() && text[end] == ' ') {
            ++end;
        }
        end = text.find_first_of(" ,", end);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        const auto f = parseForward(text.substr(at, end - at));
        if (!f) {
            return std::nullopt;
        }
        out.push_back(*f);
        at = end;
    }
    return out;
}

inline std::string formatForwards(const std::vector<Forward> &forwards) {
    std::string out;
    for (const auto &f : forwards) {
        out += (out.empty() ? "" : " ") + formatForward(f);
    }
    return out;
}

struct Computer {
    // Tabs: the computer's terminals through the daemon's protocol, switched in the side menu.
    // Matmux: matmux in an ssh terminal. Shell: a plain login shell.
    enum class Mode { Tabs, Matmux, Shell };
    std::string name;  // What the list shows.
    std::string host;  // A name or an address.
    int port = 22;
    std::string user;
    std::string jump;  // [user@]host[:port] to go through, or empty.
    Mode mode = Mode::Tabs;
    std::vector<Forward> forwards;

    // user@host, the way ssh writes it.
    std::string destination() const {
        return (user.empty() ? "" : user + "@") + host + (port == 22 ? "" : ":" + std::to_string(port));
    }
};

// A user name ssh would accept and that cannot be read as anything else.
inline bool validUser(std::string_view user) {
    if (user.empty() || user.size() > 64 || user.front() == '-') {
        return false;
    }
    for (const char c : user) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

// Why the computer cannot be saved, or empty when it can.
inline std::string computerProblem(const Computer &c) {
    if (c.name.empty() || c.name.size() > 40 || c.name.find_first_of("\t\n\r") != std::string::npos) {
        return "the name must be 1 to 40 characters";
    }
    // åäö and the like are fine: they go to ssh as Punycode (frontend/punycode.h).
    const auto host = frontend::asciiHost(c.host);
    if (!host || !frontend::safeSshHost(*host) || c.host.find('@') != std::string::npos) {
        return "the host is a name or an address, without user@";
    }
    if (c.port < 1 || c.port > 65535) {
        return "the port is 1 to 65535";
    }
    if (!validUser(c.user)) {
        return "the user name has letters, digits, '.', '_' and '-'";
    }
    const auto jump = frontend::asciiDestination(c.jump);
    if (!c.jump.empty() && (!jump || !frontend::safeSshHost(*jump))) {
        return "the jump host is [user@]host[:port]";
    }
    return {};
}

inline const char *modeName(Computer::Mode mode) {
    return mode == Computer::Mode::Shell ? "shell" : mode == Computer::Mode::Matmux ? "matmux" : "tabs";
}

inline std::string formatComputers(const std::vector<Computer> &computers) {
    std::string out;
    for (const auto &c : computers) {
        out += "matterm-computer-2\t" + c.name + "\t" + c.host + "\t" + std::to_string(c.port) + "\t" +
               c.user + "\t" + c.jump + "\t" + modeName(c.mode) + "\t" + formatForwards(c.forwards) + "\n";
    }
    return out;
}

// The computers of a file; lines that are not valid ones are skipped (a newer app's format).
inline std::vector<Computer> parseComputers(std::string_view text) {
    std::vector<Computer> out;
    std::istringstream lines{std::string(text)};
    std::string line;
    while (std::getline(lines, line)) {
        std::vector<std::string> fields;
        std::size_t start = 0;
        while (true) {
            const auto tab = line.find('\t', start);
            fields.push_back(line.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
            if (tab == std::string::npos) {
                break;
            }
            start = tab + 1;
        }
        const bool one = fields.size() == 7 && fields[0] == "matterm-computer-1";
        const bool two = fields.size() == 8 && fields[0] == "matterm-computer-2";
        if (!one && !two) {
            continue;
        }
        Computer c;
        c.name = fields[1];
        c.host = fields[2];
        const auto &port = fields[3];
        if (std::from_chars(port.data(), port.data() + port.size(), c.port).ec != std::errc{}) {
            continue;
        }
        c.user = fields[4];
        c.jump = fields[5];
        if (fields[6] == "shell") {
            c.mode = Computer::Mode::Shell;
        }
        else if (fields[6] == "matmux") {
            c.mode = Computer::Mode::Matmux;
        }
        else if (fields[6] != "tabs") {
            continue;
        }
        if (two) {
            const auto forwards = parseForwards(fields[7]);
            if (!forwards) {
                continue;
            }
            c.forwards = *forwards;
        }
        if (computerProblem(c).empty()) {
            out.push_back(std::move(c));
        }
    }
    return out;
}

} // namespace mobile
