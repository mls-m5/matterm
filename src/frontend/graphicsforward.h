#pragma once

// Graphical programs of a --daemon-host computer shown on this one
// (docs/REMOTE_DAEMON.md "Graphics"). The terminals there are the daemon's
// children, not ssh's, so ssh cannot give them a display by itself: the
// window's ssh opens a session that holds one open and says its name, and the
// owner gets `export DISPLAY=...` on the prompt line of a terminal there.
//
//   X11      a session with X11 forwarding (`ssh -X` through the tunnel's
//            master): DISPLAY=localhost:10.0 there. Shown here by the X server
//            or XWayland.
//   Wayland  waypipe: `waypipe client` here on a socket, that socket
//            forwarded there (`ssh -O forward -R`), `waypipe server` there
//            holding a Wayland display open: WAYLAND_DISPLAY=<path> there.
//
// This file is the pure part: the commands, reading the answer, the palette
// entries. SshTunnel (sshtunnel.h) runs them.
#include "commandregistry.h"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace frontend {

namespace graphicsaction {
inline constexpr const char *x11 = "graphics.x11";
inline constexpr const char *x11Stop = "graphics.x11.stop";
inline constexpr const char *wayland = "graphics.wayland";
inline constexpr const char *waylandStop = "graphics.wayland.stop";
inline constexpr const char *prompt = "graphics.prompt";
} // namespace graphicsaction

enum class GraphicsKind { X11, Wayland };

// A display that is open on the other computer.
struct GraphicsDisplay {
    GraphicsKind kind = GraphicsKind::X11;
    std::string value; // DISPLAY or WAYLAND_DISPLAY there.
    const char *variable() const { return kind == GraphicsKind::X11 ? "DISPLAY" : "WAYLAND_DISPLAY"; }
    bool operator==(const GraphicsDisplay &o) const { return kind == o.kind && value == o.value; }
};

inline const char *graphicsName(GraphicsKind kind) {
    return kind == GraphicsKind::X11 ? "X11" : "Wayland";
}

namespace graphicsdetail {
// What may be typed into a shell as it is: a display name or a path, nothing a
// shell would read as more than a word.
inline bool plainValue(const std::string &v) {
    if (v.empty() || v.size() > 256)
        return false;
    for (const char c : v) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                        c == '.' || c == '_' || c == '-' || c == ':' || c == '/';
        if (!ok)
            return false;
    }
    return true;
}
} // namespace graphicsdetail

// The session's lines that carry an answer: "MATTERM_<KEY>=<value>" (anything
// else, a greeting of a shell startup file, is skipped). Keys without "MATTERM_".
inline std::map<std::string, std::string> parseSessionAnswer(const std::string &text) {
    std::map<std::string, std::string> out;
    std::size_t from = 0;
    while (from < text.size()) {
        auto end = text.find('\n', from);
        if (end == std::string::npos)
            end = text.size();
        std::string line = text.substr(from, end - from);
        while (!line.empty() && line.back() == '\r')
            line.pop_back();
        from = end + 1;
        if (line.rfind("MATTERM_", 0) != 0)
            continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) {
            out[line.substr(8)] = "";
            continue;
        }
        out[line.substr(8, eq - 8)] = line.substr(eq + 1);
    }
    return out;
}

// The session's command for X11 (run by the other computer's shell through `sh -c '...'`): says
// the display, then waits for the end of its input (our side closing it ends it).
inline std::string x11SessionCommand() {
    return "echo \"MATTERM_DISPLAY=$DISPLAY\"; exec cat >/dev/null";
}

// The session's command for Wayland: waypipe server on the forwarded socket, holding a display open;
// says where the display is (WAYLAND_DISPLAY may be a name in XDG_RUNTIME_DIR). MATTERM_NOWAYPIPE
// when waypipe is not there.
inline std::string waylandSessionCommand(const std::string &remoteSocket) {
    return "command -v waypipe >/dev/null 2>&1 || { echo MATTERM_NOWAYPIPE; exit 3; }; "
           "exec waypipe --socket " + remoteSocket +
           " server -- sh -c \"echo MATTERM_WAYLAND=\\$WAYLAND_DISPLAY; "
           "echo MATTERM_RUNTIME=\\$XDG_RUNTIME_DIR; exec cat >/dev/null\"";
}

// WAYLAND_DISPLAY as a path, so that it works whatever XDG_RUNTIME_DIR the terminal has.
inline std::string waylandDisplayPath(const std::string &display, const std::string &runtime) {
    if (display.empty() || display.front() == '/' || runtime.empty())
        return display;
    return runtime + "/" + display;
}

// The line put on the prompt (no newline), or empty when there is nothing safe to put there.
inline std::string exportLine(const std::vector<GraphicsDisplay> &open) {
    std::string line;
    for (const auto &d : open) {
        if (!graphicsdetail::plainValue(d.value))
            continue;
        line += (line.empty() ? "export " : " ") + std::string(d.variable()) + "=" + d.value;
    }
    return line;
}

// Palette entries of a --daemon-host window; none for a local daemon.
inline std::vector<CommandEntry> graphicsEntries(bool remote, bool x11On, bool waylandOn) {
    std::vector<CommandEntry> out;
    if (!remote)
        return out;
    const auto add = [&](const char *id, const char *name, const char *description) {
        out.push_back({id, name, description, std::nullopt, {}, {}});
    };
    if (x11On)
        add(graphicsaction::x11Stop, "Graphics: stop X11", "Close the X11 display of the other computer");
    else
        add(graphicsaction::x11,
            "Graphics: X11 (ssh -X)",
            "Show X11 programs of the other computer here (also on Wayland, through XWayland)");
    if (waylandOn)
        add(graphicsaction::waylandStop, "Graphics: stop Wayland", "Close the waypipe display of the other computer");
    else
        add(graphicsaction::wayland,
            "Graphics: Wayland (waypipe)",
            "Show Wayland programs of the other computer here (needs waypipe on both computers)");
    if (x11On || waylandOn)
        add(graphicsaction::prompt,
            "Graphics: put the display on the prompt",
            "Type export DISPLAY=... in the terminal in focus (without Enter)");
    return out;
}

} // namespace frontend
