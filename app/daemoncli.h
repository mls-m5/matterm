#pragma once

#include "ptyfrontend.h"

// `matterm --daemon-list` and `--daemon-stop` (docs/REMOTE_DAEMON.md "Seeing
// and stopping daemons"), also in matmux. Both return the exit code. A
// daemon is named by its socket:
// --daemon-socket picks one, else all of this user's sockets are looked at.
int runDaemonList(const DaemonOptions &daemon);
int runDaemonStop(const DaemonOptions &daemon);
// `--daemon-upgrade`: the daemon next to this program takes over the running
// one's terminals (docs/tasks/daemon-handover.md).
int runDaemonUpgrade(const DaemonOptions &daemon);

// For programs that drive matmux (docs/MATMUX_SCRIPTING.md): no questions, no terminal needed.
// `--new --detached`: starts a terminal (daemon.attachName, daemon.attachCommand) in `cwd` (empty:
// this folder) without attaching; fails when its name is taken or it ends at once.
int runNewDetached(const DaemonOptions &daemon, const std::string &cwd);
// `--list --json` (else `--names`): the terminals.
int runTerminalList(const DaemonOptions &daemon, bool json);
// `--kill NAME`: ends the terminals called NAME (or with that id) and waits until they are gone.
int runTerminalKill(const DaemonOptions &daemon, const std::string &name);
