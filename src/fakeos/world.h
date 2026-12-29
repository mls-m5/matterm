#pragma once

#include "hardware.h"
#include "keys.h"
#include "types.h"
#include "virtualfs.h"

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace fakeos {

// How the chat reaches a server. The core opens no sockets: the host provides
// these (the browser: a JavaScript WebSocket) and reports what happens through
// System::chatOpened(), chatLine() and chatClosed(). Empty: no chat; the `chat`
// command does not exist then.
struct ChatLink {
    std::string server; // Shown in the notice, e.g. "chat.example.org".
    std::function<void()> open;
    std::function<void(const std::string &)> send;
    std::function<void()> close;
    bool available() const {
        return bool(open) && bool(send) && bool(close);
    }
};

// The editor beside the pretend system: the host shows one on a file's text
// (the browser: medit over the terminal's pane) and reports through
// System::editorSaved(), editorClosed() and editorFailed(). `close` ends one
// the system gave up on (a reset). Empty: no `edit` command.
struct EditorLink {
    // `keymap`: "vim" (opened as `vim`/`vi`) or "" (medit's default).
    std::function<void(const std::string &path,
                       const std::string &text,
                       const std::string &keymap)>
        open;
    std::function<void()> close;
    bool available() const {
        return bool(open) && bool(close);
    }
};
// Commands whose work the host does, outside the pretend system (an embedding
// page runs a compiler in a Web Worker, say). Each one is a file
// `#!builtin host NAME` in `directory`, so `which`, `ls` and Tab see it, and
// `help` and `man` list it. Running it starts the inline `host` program: it
// calls `start` with the arguments (NAME first) and the working directory,
// prints what the host reports through System::hostOutput() and ends at
// System::hostExit(), whose code becomes `$?`. One runs at a time; Ctrl-C
// calls `interrupt`, and the host still reports the exit. The core does no
// I/O for it: the host may read the virtual files it needs (World::fs).
// Empty: no host commands.
struct HostCommand {
    std::string name;    // Letters, digits, '.', '_', '+' and '-' (c++).
    std::string summary; // For `help` and `man`.
    std::string directory = "/usr/local/bin";
};
struct HostCommandLink {
    std::vector<HostCommand> commands;
    // The command runs: its arguments (NAME first), the shell's directory and
    // the terminal's size (for COLUMNS and LINES; see `resize`).
    std::function<void(const std::vector<std::string> &args,
                       const std::string &cwd,
                       int columns,
                       int rows)>
        start;
    std::function<void()> interrupt;
    // Optional: a line the user typed while the running command takes input
    // (System::hostInput): `text` with its "\n" after Enter; at Ctrl-D the
    // line so far without one, and `eof` true when it was empty (the end of
    // the input, as a terminal's line discipline does).
    std::function<void(const std::string &text, bool eof)> input;
    // Optional: `reset` restored the first state (the host's files are back).
    // A host that keeps the user's files elsewhere forgets them here.
    std::function<void()> reset;
    // Optional: the terminal changed size while the command runs.
    std::function<void(int columns, int rows)> resize;
    bool available() const {
        return bool(start) && !commands.empty();
    }
    const HostCommand *find(const std::string &name) const {
        for (const auto &command : commands) {
            if (command.name == name) {
                return &command;
            }
        }
        return nullptr;
    }
};
// A file the host adds to the first world (and again after `reset`): example
// files to try, say. A relative path is in the user's home directory; the user
// owns the file and the directories created for it.
struct HostFile {
    std::string path;
    std::string data;
    std::uint16_t mode = 0644;
};

// Everything a command, a program or an easter egg may read or change: the
// virtual file system, the shell's state, the clock and the discoveries made so
// far. There are no globals; one World belongs to one System.
struct World {
    VirtualFs fs;
    std::string user = "guest";
    std::string hostname = "matterm";
    // Running as the standalone Mattrix OS program, not inside matterm: the
    // intro and `about` use the OS name only.
    bool standalone = false;
    std::string cwd = "/home/guest";
    std::map<std::string, std::string> env;
    int lastStatus = 0;
    std::vector<std::string> history;
    int columns = 80, rows = 24;
    Capabilities caps;
    // The terminal's default background: animations fade to it, so leaving the
    // alternate screen shows no jump.
    Rgb background{30, 30, 30};
    Rng rng;
    Time now{0};               // Time since the system started.
    std::int64_t bootUnix = 0; // Unix seconds at start; see unixNow().
    // Names of discoveries (easter eggs found, programs unlocked).
    std::set<std::string> flags;
    // Pips reported by programs (typed text) are collected here and handed to
    // Config::onBeep by the System; nothing is collected when sound is off.
    bool sound = false;          // Pips are on (`sound on|off`).
    bool soundAvailable = false; // The host can play them.
    // The dramatic typing speed (revealed text and its pips): `slow on|off`.
    bool slow = false;
    // How grumpy the system is about repeated greetings, by group (eggs.h).
    std::map<std::string, int> moods;
    bool rebootRequest = false;
    // A yes/no question the system waits to have answered with one key; yes
    // crashes the machine (the rm -rf --no-preserve-root egg).
    std::string crashQuestion;
    ChatLink chat;
    EditorLink editor;
    HostCommandLink host;
    bool chatQuestion = false; // `chat` asked "Connect? [y/N]" and waits.
    bool slowAsked =
        false; // `slow on` was typed: reveal even if the host set no pace.
    std::vector<Beep> beeps;
    void beep(double frequency, int durationMs, double volume = 0.3) {
        if (sound) {
            beeps.push_back({frequency, durationMs, volume, Time{0}});
        }
    }
    // Set by commands, handled by the System after the command line ran.
    std::optional<int> exitRequest;
    bool resetRequest = false;
    struct Launch {
        std::string name;
        std::vector<std::string> args;
        std::string input; // Text for the program (a pager's file), if any.
    };
    // The text handed to the program that is starting (read in its begin()).
    std::string programInput;
    std::optional<Launch> launch;

    std::int64_t unixNow() const {
        return bootUnix +
               std::chrono::duration_cast<std::chrono::seconds>(now).count();
    }
    // Seconds since the system booted (see hardware::kBootUnix), by the host's
    // clock plus the session's time: it only ever counts up.
    std::int64_t uptimeSeconds() const {
        return std::max<std::int64_t>(0, unixNow() - hardware::kBootUnix);
    }
    std::string home() const {
        const auto it = env.find("HOME");
        return it == env.end() ? "/" : it->second;
    }
    std::string path(const std::string &relative) const {
        return VirtualFs::normalize(cwd, relative);
    }
};

// Fills `world` with the initial virtual system for its user and clock.
void seedWorld(World &world);
// The host's commands (World::host) and files, after seedWorld().
void seedHost(World &world, const std::vector<HostFile> &files);
// The welcome text for the current typing-speed setting (also /etc/motd).
std::string motdText(const World &world);

} // namespace fakeos
