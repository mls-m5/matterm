# Driving matmux from a program

For a program that keeps terminals running in the daemon and lets a person attach later (an agent
launcher, a test runner). These commands ask nothing, need no terminal and say what went wrong on
stderr with a non-zero exit code. They work on this computer's daemon (`--daemon-socket PATH` picks
another socket); for another computer, run them there over ssh.

## Start a terminal without attaching

```
matmux --new --detached --name NAME [--cwd DIR] [-- COMMAND...]
```

Starts the daemon when none runs, then the terminal: COMMAND (at most 32 words), or the user's shell
without one, in DIR (default: the current folder). Exits 0 once the program runs. Exits 1 when:

- a terminal called NAME already runs (the check is matmux's own, just before starting: two
  programs that start the same name at the same moment can both get it);
- DIR is not a folder;
- the program cannot start, or it ended within 0.2 s.

Exit code 2 is a bad command line (a name longer than 64 bytes or with control characters). The
terminal starts at the size of matmux's own terminal, else 80×24; the first client to attach sets its
own size. Inside it, `MATTERM_SESSION` is the terminal's id (the `id` of the list below).

`--cwd` also works with a plain `--new`, which attaches at once.

## List the terminals

```
matmux --list             # the names, one per line (same as --list --names)
matmux --list --json
```

`--names` leaves out terminals without a name. `--json` prints an array, one terminal per line, its
keys always in this order:

```
[
{"id":"329dd306d9da2aac2c00a1ab350979ab","name":"pis-app-main","attached":false,"pid":4876,"cwd":"/home/me/app","command":["claude"]},
{"id":"e6835b941e1a65da08e5c00a65c141c5","name":null,"attached":true,"pid":4883,"cwd":"/home/me","command":[]}
]
```

- `name`: null when it has none.
- `attached`: a client shows it now.
- `pid`: the process the terminal started (the shell or COMMAND). null with a daemon older than
  1.3.9.
- `cwd`, `command`: of what runs in it now; `command` is empty while a shell waits for a command.
  Both null or empty when unknown.

A terminal whose program has ended is not listed: the daemon removes it. With no daemon running the
list is empty (`[]`), exit code 0. The output has no escape sequences.

## End a terminal

```
matmux --kill NAME
```

Ends every terminal called NAME (or the one whose id is NAME) the way closing a pane does: the
program is hung up (SIGHUP) and killed after a short grace. Exits 0 once they are gone from the
list (their processes have ended; the daemon may collect a zombie a moment later), 1 when no
terminal has that name or one still runs after 10 s.

## Attach

```
matmux --attach NAME
```

Opens the terminal called NAME (the most recently used, when several are). Exits 1 at once with a
message when none is; `matmux --attach` alone shows the list.
