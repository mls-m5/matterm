#pragma once

// What the phone app runs on the computer over ssh (docs/ANDROID_PLAN.md, phase 2): find matmux,
// install matmux and matterm-daemon from the app when the computer has none, and start matmux in a
// PTY. Pure text: the scripts and the reading of their answers, unit-tested without a network.
//
// Every command goes through `sh -c`, so it works whatever the login shell is (fish, say). Files go
// where `--daemon-install` and tools/update-local.sh put them: ~/.local/share/matterm/bin, as
// versioned names with the stable names matmux and matterm-daemon pointing at them.

#include <optional>
#include <string>
#include <string_view>

namespace mobile {

inline std::string shellQuote(std::string_view text) {
    std::string out = "'";
    for (const char c : text) {
        if (c == '\'') {
            out += "'\\''";
        }
        else {
            out += c;
        }
    }
    return out + "'";
}

// A script for the remote login shell, run by sh.
inline std::string viaSh(std::string_view script) {
    return "sh -c " + shellQuote(script);
}

inline constexpr std::string_view installDir = "$HOME/.local/share/matterm/bin";

// Prints "matmux PATH" when there is a matmux (the installed one first, then one on PATH), else
// "none SYSTEM MACHINE" (uname -sm), for the question whether the app's copy would run there.
inline std::string probeScript() {
    return "d=\"" + std::string(installDir) +
           "\"; if [ -x \"$d/matmux\" ]; then echo \"matmux $d/matmux\"; "
           "elif p=$(command -v matmux 2>/dev/null) && [ -n \"$p\" ]; then echo \"matmux $p\"; "
           "else echo \"none $(uname -sm)\"; fi";
}

struct Probe {
    std::string matmux; // Its path, when there is one.
    std::string system; // Otherwise "Linux x86_64" and the like.
};

// The probe's answer; nothing when the output is not one (the login shell printed something else
// first: only the last line counts).
inline std::optional<Probe> parseProbe(std::string_view output) {
    while (!output.empty() && (output.back() == '\n' || output.back() == '\r')) {
        output.remove_suffix(1);
    }
    if (const auto newline = output.rfind('\n'); newline != std::string_view::npos) {
        output.remove_prefix(newline + 1);
    }
    Probe probe;
    if (output.rfind("matmux ", 0) == 0 && output.size() > 7) {
        probe.matmux = std::string(output.substr(7));
        return probe;
    }
    if (output.rfind("none ", 0) == 0) {
        probe.system = std::string(output.substr(5));
        return probe;
    }
    return std::nullopt;
}

// Prints "daemon own VERSIONTEXT" or "daemon other VERSIONTEXT" for the matterm-daemon beside
// `matmux` (else the one on PATH): "own" when it is the copy an app installed
// (~/.local/share/matterm/bin), "other" for one the owner put there. Nothing without a daemon.
inline std::string daemonVersionScript(std::string_view matmux) {
    return "m=" + shellQuote(matmux) +
           "; x=\"${m%/*}/matterm-daemon\"; [ -x \"$x\" ] || x=$(command -v matterm-daemon) || exit 0; "
           "case \"$m\" in \"" + std::string(installDir) + "/\"*) o=own;; *) o=other;; esac; "
           "echo \"daemon $o $(\"$x\" --version 2>/dev/null | head -n 1)\"";
}

struct DaemonThere {
    bool own = false;     // The copy an app installed, not the owner's own.
    std::string version;  // Its --version line ("matterm-daemon 1.3.7+abc"), maybe empty.
};

// The answer of daemonVersionScript (its last line); nothing when there is no daemon.
inline std::optional<DaemonThere> parseDaemonVersion(std::string_view output) {
    while (!output.empty() && (output.back() == '\n' || output.back() == '\r')) {
        output.remove_suffix(1);
    }
    if (const auto newline = output.rfind('\n'); newline != std::string_view::npos) {
        output.remove_prefix(newline + 1);
    }
    DaemonThere d;
    if (output.rfind("daemon own", 0) == 0) {
        d.own = true;
        output.remove_prefix(10);
    }
    else if (output.rfind("daemon other", 0) == 0) {
        output.remove_prefix(12);
    }
    else {
        return std::nullopt;
    }
    while (!output.empty() && output.front() == ' ') {
        output.remove_prefix(1);
    }
    d.version = std::string(output);
    return d;
}

// The copy the app carries runs on this system.
inline bool bundleRuns(const Probe &probe) {
    return probe.system == "Linux x86_64";
}

// Where matterm's releases are: BASE/vVERSION/ has matmux-linux-x86_64, matterm-daemon-linux-x86_64
// and SHA256SUMS (.github/workflows/release.yml makes them).
inline constexpr std::string_view releaseBase = "https://github.com/mls-m5/matterm/releases/download";

// Run on the computer when the app carries no programs (an APK built with --no-bundle): fetches
// the release `version`'s matmux and matterm-daemon with curl or wget, checks them against the
// release's SHA256SUMS, and installs them as installScript does (versioned names from their
// --version, the stable names pointing at them). Prints "installed" when every step worked.
inline std::string downloadScript(std::string_view base, std::string_view version) {
    return "set -e; umask 077; d=\"" + std::string(installDir) + "\"; mkdir -p \"$d\"; chmod 700 \"$d\"; "
           "b=" + shellQuote(std::string(base) + "/v" + std::string(version)) + "; "
           "t=$(mktemp -d \"$d/.download.XXXXXX\"); trap 'rm -rf \"$t\"' EXIT; "
           "get() { if command -v curl >/dev/null 2>&1; then curl -fsSL -o \"$2\" \"$1\"; "
           "elif command -v wget >/dev/null 2>&1; then wget -q -O \"$2\" \"$1\"; "
           "else echo 'neither curl nor wget is there'; exit 3; fi; }; "
           "get \"$b/SHA256SUMS\" \"$t/SHA256SUMS\"; "
           "for p in matterm-daemon matmux; do get \"$b/$p-linux-x86_64\" \"$t/$p-linux-x86_64\"; done; "
           "(cd \"$t\" && for p in matterm-daemon matmux; do grep \" $p-linux-x86_64\\$\" SHA256SUMS; done "
           "| sha256sum -c --status) || { echo 'the downloaded programs do not match SHA256SUMS'; exit 4; }; "
           "for p in matterm-daemon matmux; do f=\"$t/$p-linux-x86_64\"; chmod 700 \"$f\"; "
           "v=$(\"$f\" --version | sed -n 's/^[a-z-]* \\([0-9]*\\.[0-9]*\\.[0-9]*\\)+\\([0-9a-f]\\{8\\}\\).*$/\\1-\\2/p'); "
           "[ -n \"$v\" ] || { echo \"$p --version: no version\"; exit 5; }; "
           "mv -f \"$f\" \"$d/$p-$v\"; ln -sfn \"$p-$v\" \"$d/.link.$$\"; mv -fT \"$d/.link.$$\" \"$d/$p\"; done; "
           "echo installed";
}

// Reads a program from standard input into DIR/NAME (a new versioned name: a running older one
// keeps its file), then points DIR/LINK at it. Prints "installed" at the end, so the app knows
// every step worked. `name` and `link` are checked by safeFileName.
inline std::string installScript(std::string_view name, std::string_view link) {
    const std::string n = shellQuote(name), l = shellQuote(link);
    return "set -e; umask 077; d=\"" + std::string(installDir) +
           "\"; mkdir -p \"$d\"; chmod 700 \"$d\"; t=\"$d/.upload.$$\"; cat > \"$t\"; "
           "chmod 700 \"$t\"; mv -f \"$t\" \"$d/\"" + n + "; ln -sfn " + n +
           " \"$d/.link.$$\"; mv -fT \"$d/.link.$$\" \"$d/\"" + l + "; echo installed";
}

// Names the install script writes: letters, digits, '.', '_', '-', not starting with '.'.
inline bool safeFileName(std::string_view name) {
    if (name.empty() || name.size() > 128 || name.front() == '.') {
        return false;
    }
    for (const char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

// What the PTY runs: matmux at `path`, opening the most recently used terminal (a new one when
// there is none); a matmux older than --last shows its list instead. `exec` so that the channel's
// exit status is matmux's.
inline std::string matmuxCommand(std::string_view path) {
    const std::string m = shellQuote(path);
    return viaSh("if " + m + " --help 2>&1 | grep -q -e --last; then exec " + m + " --last; fi; exec " + m);
}

// Starts the daemon beside `matmux` (else the one on PATH) unless one runs, an older one giving it
// its terminals, and prints its socket's path as the last line (docs/REMOTE_DAEMON.md, as
// --daemon-host does).
inline std::string daemonSocketScript(std::string_view matmux) {
    return "m=" + shellQuote(matmux) +
           "; x=\"${m%/*}/matterm-daemon\"; [ -x \"$x\" ] || x=$(command -v matterm-daemon) || "
           "{ echo 'no matterm-daemon' >&2; exit 3; }; exec \"$x\" --ensure --take-over --print-socket";
}

// Puts a public key line into ~/.ssh/authorized_keys unless it is there already.
inline std::string authorizeKeyScript(std::string_view publicKey) {
    const std::string key = shellQuote(publicKey);
    return "set -e; umask 077; mkdir -p \"$HOME/.ssh\"; f=\"$HOME/.ssh/authorized_keys\"; "
           "touch \"$f\"; grep -qxF " + key + " \"$f\" || printf '%s\\n' " + key +
           " >> \"$f\"; echo authorized";
}

} // namespace mobile
