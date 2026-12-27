// matmux: matterm --attach-tty without the window libraries
// (docs/tasks/daemon-versioning.md). One file that can be copied to another
// computer and run over ssh (`ssh -t host matmux`): lists the terminals of the
// daemon, takes one over, and also lists and stops daemons.
#include "attachtty.h"
#include "daemoncli.h"
#include "daemonclient.h"
#include "settingsrun.h"
#include "socketpath.h"
#include "version.h"

#include <exception>
#include <unistd.h>
#include <iostream>
#include <string>
#include <vector>

namespace {
void usage(std::ostream &out) {
    out << "usage: matmux [--daemon-socket PATH] [--daemon-host [USER@]HOST "
           "[--daemon-install] [--yes]\n"
           "                      [--ssh-arg ARG]...] [--daemon-list | "
           "--daemon-stop | --daemon-upgrade | --version]\n"
           "       matmux [--daemon-socket PATH] --new [--name NAME] [-- "
           "COMMAND...]\n"
           "       matmux [--daemon-socket PATH] --attach [NAME] | --last\n"
           "       matmux [--daemon-socket PATH] --new --detached [--name NAME] [--cwd DIR] [-- COMMAND...]\n"
           "       matmux [--daemon-socket PATH] --list [--json | --names] | --kill NAME\n"
           "  Without arguments: the list of the terminals in the daemon with "
           "\"New "
           "terminal\" chosen\n"
           "  (Enter starts one with your shell); when none runs, a new "
           "terminal "
           "at once (the daemon is\n"
           "  started when missing). Leave a terminal with Ctrl+B d: it keeps "
           "running.\n"
           "  --settings            edit this computer's settings in the "
           "current terminal\n"
           "  --attach              the same list with the first terminal "
           "chosen "
           "(Ctrl+B l is the\n"
           "                        list again)\n"
           "  --attach NAME         open the terminal called NAME at once (the "
           "most recently used\n"
           "                        of them; a terminal without a name goes by "
           "its folder)\n"
           "  --last                open the most recently used terminal at "
           "once, also when\n"
           "                        another client has it (a new terminal when "
           "none runs)\n"
           "  --daemon-socket PATH  the daemon on this socket (default: the "
           "compatible daemon in\n"
           "                        $XDG_RUNTIME_DIR/matterm)\n"
           "  --daemon-host HOST    the daemon of another computer, through an "
           "ssh tunnel\n"
           "  --daemon-install      with --daemon-host: use our own "
           "matterm-daemon there\n"
           "  --yes                 copy without asking\n"
           "  --ssh-arg ARG         an extra argument for ssh (repeatable)\n"
           "  --perf-log FILE       write a performance log (echo latency, "
           "round trip, bytes, parse time, CPU)\n"
           "                        one line per second to FILE (also: "
           "MATTERM_PERF_LOG=FILE)\n"
           "  --rendered            draw the terminal cell by cell in the "
           "alternate screen (status line,\n"
           "                        no host scrollback) instead of passing its "
           "output through\n"
           "  --new                 start a terminal (your shell, or COMMAND) "
           "in the daemon, started when\n"
           "                        missing, and attach to it at once; the "
           "program ends the client\n"
           "  --name NAME           with --new: a name for the terminal\n"
           "  --detached            with --new: start it and do not attach; exits 0 once it runs, 1 when\n"
           "                        NAME is taken or it cannot start (for programs: no questions)\n"
           "  --cwd DIR             with --new: the folder it starts in (default: this one)\n"
           "  --list                the names of the terminals, one per line (--names); --json: an array\n"
           "                        of {id, name, attached, pid, cwd, command}, one terminal per line\n"
           "  --kill NAME           end the terminals called NAME (or with that id): hang up, killed\n"
           "                        after a short grace; exits 0 when they are gone, 1 when none is\n"
           "  --daemon-list         list the daemons of this user (socket, "
           "pid, version, terminals)\n"
           "  --daemon-stop         stop a daemon after asking\n"
           "  --daemon-upgrade      let the daemon of this matmux take over "
           "the terminals of\n"
           "                        the running one; the programs keep "
           "running\n"
           "  --version             print the control version this program "
           "speaks\n";
}
} // namespace

int main(int argc, char **argv) {
    DaemonOptions options;
    options.enabled = true;
    options.attachProgram = "matmux --attach";
    options.rendered = false; // Passthrough: the host terminal keeps its
                              // scrollback. --rendered: cell by cell.
    bool list = false, stop = false, upgrade = false, attach = false, settingsMode = false;
    bool detached = false, terminals = false, json = false, names = false;
    std::string cwd, kill;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--settings") {
            settingsMode = true;
            continue;
        }
        if (arg == "--attach") {
            attach = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                options.attachTo = argv[++i];
            }
            continue;
        }
        if (arg == "--last") {
            options.attachLast = true;
            continue;
        }
        if (arg == "--perf-log" && i + 1 < argc) {
            options.perfLog = argv[++i];
            continue;
        }
        if (arg == "--rendered") {
            options.rendered = true;
            continue;
        }
        if (arg == "--help" || arg == "-h") {
            usage(std::cout);
            return 0;
        }
        if (arg == "--version") {
            std::cout << "matmux " << mtd::toString(mtd::ownVersion()) << "\n";
            return 0;
        }
        if (arg == "--") {
            while (++i < argc) {
                options.attachCommand.emplace_back(argv[i]);
            }
            break;
        }
        if (arg == "--new") {
            options.attachNew = true;
        }
        else if (arg == "--detached") {
            detached = true;
        }
        else if (arg == "--cwd" && i + 1 < argc) {
            cwd = argv[++i];
        }
        else if (arg == "--list") {
            terminals = true;
        }
        else if (arg == "--json") {
            json = true;
        }
        else if (arg == "--names") {
            names = true;
        }
        else if (arg == "--kill" && i + 1 < argc) {
            kill = argv[++i];
        }
        else if (arg == "--name" && i + 1 < argc) {
            options.attachName = argv[++i];
        }
        else if (arg == "--daemon-list") {
            list = true;
        }
        else if (arg == "--daemon-stop") {
            stop = true;
        }
        else if (arg == "--daemon-upgrade") {
            upgrade = true;
        }
        else if (arg == "--daemon-install") {
            options.installAlways = true;
        }
        else if (arg == "--yes") {
            options.assumeYes = true;
        }
        else if (arg == "--daemon-socket" && i + 1 < argc) {
            options.socketPath = argv[++i];
        }
        else if (arg == "--daemon-host" && i + 1 < argc) {
            options.host = argv[++i];
        }
        else if (arg == "--ssh-arg" && i + 1 < argc) {
            options.sshArguments.emplace_back(argv[++i]);
        }
        else {
            usage(std::cerr);
            return 2;
        }
    }
    // For programs (docs/MATMUX_SCRIPTING.md): each on its own.
    const bool others = attach || list || stop || upgrade || settingsMode || options.attachLast;
    if ((json || names) && !terminals) {
        std::cerr << "--json and --names are for --list\n";
        return 2;
    }
    if (terminals || !kill.empty()) {
        if (others || options.attachNew || detached || !cwd.empty() || !options.attachName.empty() ||
            !options.attachCommand.empty() || (terminals && !kill.empty()) || (json && names)) {
            std::cerr << "--list and --kill NAME go on their own (--list with --json or --names)\n";
            return 2;
        }
        try {
            return terminals ? runTerminalList(options, json) : runTerminalKill(options, kill);
        }
        catch (const std::exception &error) {
            std::cerr << error.what() << '\n';
            return 1;
        }
    }
    if ((detached || !cwd.empty()) && (!options.attachNew || others)) {
        std::cerr << "--detached and --cwd are for --new\n";
        return 2;
    }
    if (!cwd.empty() && !detached && ::chdir(cwd.c_str()) != 0) {
        std::cerr << "matmux: no such folder: " << cwd << "\n";
        return 1;
    }
    if (detached) {
        try {
            return runNewDetached(options, cwd);
        }
        catch (const std::exception &error) {
            std::cerr << error.what() << '\n';
            return 1;
        }
    }
    if (settingsMode) {
        if (attach || list || stop || upgrade || options.attachNew ||
            !options.attachName.empty() || !options.attachCommand.empty()) {
            std::cerr << "--settings is a mode of its own; do not combine it "
                         "with other commands\n";
            return 2;
        }
        return runSettings(); // No daemon or SSH: this computer's settings.
    }
    // A name or a command is for a new terminal. Without any mode: the list
    // with New terminal chosen, or a new terminal at once when none runs.
    if (options.attachLast &&
        (attach || list || stop || upgrade || options.attachNew ||
         !options.attachName.empty() || !options.attachCommand.empty())) {
        std::cerr << "--last opens a terminal on its own; do not combine it "
                     "with --attach, --new or a command\n";
        return 2;
    }
    if (!attach && !list && !stop && !upgrade && !options.attachNew &&
        !options.attachLast) {
        if (options.attachName.empty() && options.attachCommand.empty()) {
            options.attachDefault = true;
        }
        else {
            options.attachNew = true;
        }
    }
    if (attach && (!options.attachName.empty() ||
                   !options.attachCommand.empty() || options.attachNew)) {
        std::cerr << "--attach opens a terminal or the list; --new, --name "
                     "and a command start one\n";
        return 2;
    }
    if (attach && (list || stop || upgrade)) {
        std::cerr << "--attach cannot be combined with --daemon-list, "
                     "--daemon-stop or --daemon-upgrade\n";
        return 2;
    }
    if (options.attachNew && (list || stop || upgrade)) {
        std::cerr
            << "--new cannot be combined with --daemon-list or --daemon-stop\n";
        return 2;
    }
    if (int(list) + int(stop) + int(upgrade) > 1) {
        std::cerr << "--daemon-list, --daemon-stop and --daemon-upgrade cannot be combined\n";
        return 2;
    }
    if ((options.installAlways || options.assumeYes) && options.host.empty()) {
        std::cerr << "--daemon-install and --yes are for --daemon-host\n";
        return 2;
    }
    try {
        if (list) {
            return runDaemonList(options);
        }
        if (stop) {
            return runDaemonStop(options);
        }
        if (upgrade) {
            return runDaemonUpgrade(options);
        }
        return runAttachTty(options);
    }
    catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
