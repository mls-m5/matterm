#pragma once

// `matmux --list --json` and `--list --names`: the daemon's terminals for programs that drive
// matmux (docs/MATMUX_SCRIPTING.md). Plain text, no escape sequences, one terminal per line.

#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace frontend {

struct ScriptTerminal {
    std::string id;   // The daemon's id (MATTERM_SESSION inside the terminal).
    std::string name; // Empty: none.
    bool attached = false;
    std::optional<std::uint32_t> pid; // The process the terminal started; unknown with an older daemon.
    std::string cwd;                  // Of what runs in it now; empty when unknown.
    std::vector<std::string> command; // What runs in the foreground; empty while a shell waits.
};

// A JSON string: quotes, backslashes and control characters escaped; other text (valid UTF-8,
// as the daemon sends) as it is.
inline std::string jsonString(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        }
        else if (c == '\n') {
            out += "\\n";
        }
        else if (c == '\t') {
            out += "\\t";
        }
        else if (u < 0x20 || u == 0x7f) {
            char buffer[8];
            std::snprintf(buffer, sizeof buffer, "\\u%04x", unsigned(u));
            out += buffer;
        }
        else {
            out += c;
        }
    }
    return out + "\"";
}

// A JSON array, one terminal per line, its keys always in the same order.
inline std::string terminalsJson(const std::vector<ScriptTerminal> &terminals) {
    if (terminals.empty()) {
        return "[]\n";
    }
    std::string out = "[\n";
    for (std::size_t i = 0; i < terminals.size(); ++i) {
        const auto &t = terminals[i];
        out += "{\"id\":" + jsonString(t.id) + ",\"name\":" + (t.name.empty() ? "null" : jsonString(t.name)) +
               ",\"attached\":" + (t.attached ? "true" : "false") +
               ",\"pid\":" + (t.pid ? std::to_string(*t.pid) : "null") +
               ",\"cwd\":" + (t.cwd.empty() ? "null" : jsonString(t.cwd)) + ",\"command\":[";
        for (std::size_t j = 0; j < t.command.size(); ++j) {
            out += (j ? "," : "") + jsonString(t.command[j]);
        }
        out += i + 1 < terminals.size() ? "]},\n" : "]}\n";
    }
    return out + "]\n";
}

// The names, one per line; terminals without a name are left out.
inline std::string terminalNames(const std::vector<ScriptTerminal> &terminals) {
    std::string out;
    for (const auto &t : terminals) {
        if (!t.name.empty()) {
            out += t.name + "\n";
        }
    }
    return out;
}

} // namespace frontend
