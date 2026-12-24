#pragma once

// The computers the phone app connects to, saved as one line each in a small text file in the
// app's own storage: fields separated by tabs, after a version word. Pure, unit-tested.
//   matterm-computer-1 <name> <host> <port> <user> <jump> <mode>

#include "sshhost.h"

#include <charconv>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace mobile {

struct Computer {
    enum class Mode { Matmux, Shell };
    std::string name;  // What the list shows.
    std::string host;  // A name or an address.
    int port = 22;
    std::string user;
    std::string jump;  // [user@]host[:port] to go through, or empty.
    Mode mode = Mode::Matmux;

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
    if (!frontend::safeSshHost(c.host) || c.host.find('@') != std::string::npos) {
        return "the host is a name or an address, without user@";
    }
    if (c.port < 1 || c.port > 65535) {
        return "the port is 1 to 65535";
    }
    if (!validUser(c.user)) {
        return "the user name has letters, digits, '.', '_' and '-'";
    }
    if (!c.jump.empty() && !frontend::safeSshHost(c.jump)) {
        return "the jump host is [user@]host[:port]";
    }
    return {};
}

inline std::string formatComputers(const std::vector<Computer> &computers) {
    std::string out;
    for (const auto &c : computers) {
        out += "matterm-computer-1\t" + c.name + "\t" + c.host + "\t" + std::to_string(c.port) + "\t" +
               c.user + "\t" + c.jump + "\t" + (c.mode == Computer::Mode::Shell ? "shell" : "matmux") +
               "\n";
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
        if (fields.size() != 7 || fields[0] != "matterm-computer-1") {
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
        else if (fields[6] != "matmux") {
            continue;
        }
        if (computerProblem(c).empty()) {
            out.push_back(std::move(c));
        }
    }
    return out;
}

} // namespace mobile
