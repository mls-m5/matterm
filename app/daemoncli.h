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
