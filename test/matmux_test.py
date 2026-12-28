#!/usr/bin/env python3
"""matmux: version, list and stop against a real daemon (private socket folder), and that
the binary has no window library. Usage: matmux_test.py matmux matterm-daemon"""
import os, subprocess, sys, tempfile, shutil, re

attach, daemon = sys.argv[1], sys.argv[2]
runtime = tempfile.mkdtemp(prefix="mta")
env = dict(os.environ, XDG_RUNTIME_DIR=runtime,
           # The desktop session's environment reaches the terminals; the starter's own terminal not.
           DBUS_SESSION_BUS_ADDRESS="unix:path=/matterm-test-bus", SSH_TTY="/dev/pts/matterm-test")
ok = True

def check(cond, what):
    global ok
    print(("pass  " if cond else "FAIL  ") + what)
    ok = ok and bool(cond)

def run(*args, stdin=None):
    return subprocess.run(list(args), env=env, capture_output=True, text=True, input=stdin, timeout=30)

try:
    v = run(attach, "--version")
    check(v.returncode == 0 and re.search(r"matmux \d+\.\d+\.\d+\+", v.stdout), "--version prints format.breaking.additive+hash")
    check("SDL" not in subprocess.run(["ldd", attach], capture_output=True, text=True).stdout, "no SDL in the dynamic dependencies")
    check(run(attach, "--daemon-list").stdout.startswith("No daemon found"), "list with no daemon")
    sock = run(daemon, "--ensure", "--print-socket").stdout.strip()
    check(re.search(r"daemon-\d+\.\d+\.\d+\.sock$", sock), "the daemon listens on a versioned socket: " + sock)
    out = run(attach, "--daemon-list").stdout
    check(sock in out and "terminals" in out, "list names the socket and terminals")
    # No arguments: a new terminal with the shell (one line first when terminals already run); Ctrl+B d
    # leaves it running.
    import pty, time, select, fcntl, termios, struct

    def session(*args):
        pid, fd = pty.fork()
        if pid == 0:
            os.environ["XDG_RUNTIME_DIR"] = runtime
            os.environ["SHELL"] = "/bin/sh"
            os.execv(attach, [attach, *args])
        fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 80, 0, 0))
        return pid, fd

    def read_until(fd, needle, seconds=10):
        end, raw = time.time() + seconds, b""
        while time.time() < end:
            r, _, _ = select.select([fd], [], [], 0.1)
            if r:
                try:
                    chunk = os.read(fd, 65536)
                except OSError:
                    break
                raw += chunk
                if needle in re.sub(rb"\x1b\[[0-9;?<]*[A-Za-z]", b"", raw).replace(b" ", b""):
                    return True, raw
        return False, raw

    pid, fd = session()
    ok1, raw = read_until(fd, b"Ctrl+B")
    check(ok1, "matmux without arguments starts a new terminal at once when none runs (the keys line)")
    check(b"running terminals" not in raw, "no list when none runs")
    os.write(fd, b"\x02d")
    _, st = os.waitpid(pid, 0)
    check(os.WIFEXITED(st) and os.WEXITSTATUS(st) == 0, "Ctrl+B d leaves with exit code 0")
    check("1 terminals" in run(attach, "--daemon-list").stdout, "and the terminal keeps running")
    pid, fd = session()
    ok2, raw = read_until(fd, b"runningterminals")
    check(ok2 and b"Newterminal" in re.sub(rb"\x1b\[[0-9;?<]*[A-Za-z]", b"", raw).replace(b" ", b""),
          "the next matmux shows the list, with New terminal in it")
    os.write(fd, b"\r")  # New terminal is chosen: Enter starts one.
    ok2b, raw = read_until(fd, b"Ctrl+B")
    check(ok2b, "and Enter starts a new terminal")
    os.write(fd, b"\x02d")
    os.waitpid(pid, 0)
    check("2 terminals" in run(attach, "--daemon-list").stdout, "a second terminal was made")
    pid, fd = session("--attach")
    ok3, raw = read_until(fd, b"New terminal")
    check(ok3 or b"terminal" in raw, "matmux --attach shows the list")
    os.write(fd, b"q")
    _, st = os.waitpid(pid, 0)
    check(os.WIFEXITED(st), "q leaves the list")
    # For programs (docs/MATMUX_SCRIPTING.md): start detached, list as JSON, end by name.
    import json
    work = tempfile.mkdtemp(prefix="mtw")
    marker = os.path.join(work, "id")
    new = run(attach, "--new", "--detached", "--name", "pis-app-main", "--cwd", work, "--",
              "/bin/sh", "-c", "echo \"$MATTERM_SESSION\" > " + marker +
              "; echo \"$DBUS_SESSION_BUS_ADDRESS|$SSH_TTY\" > " + marker + ".env; exec sleep 60")
    check(new.returncode == 0 and new.stdout == "", "--new --detached starts a terminal and exits 0: " + new.stderr)
    dup = run(attach, "--new", "--detached", "--name", "pis-app-main", "--", "sleep", "60")
    check(dup.returncode == 1 and "already runs" in dup.stderr, "a name that runs already is refused")
    check(run(attach, "--new", "--detached", "--cwd", "/no/such", "--", "sleep", "60").returncode == 1,
          "a folder that does not exist is refused")
    check(run(attach, "--new", "--detached", "--", "/no/such/program").returncode == 1,
          "a program that cannot start is an error")
    listed = run(attach, "--list", "--json")
    terminals = json.loads(listed.stdout) if listed.returncode == 0 else []
    mine = [t for t in terminals if t["name"] == "pis-app-main"]
    check(len(mine) == 1 and "\x1b" not in listed.stdout, "--list --json lists it, without escape sequences")
    if mine:
        t = mine[0]
        check(t["attached"] is False and t["cwd"] == os.path.realpath(work) and isinstance(t["pid"], int),
              "with attached, its folder and the program's pid: " + json.dumps(t))
        alive = False
        try:
            os.kill(t["pid"], 0)
            alive = True
        except OSError:
            pass
        check(alive, "the pid is a process that runs")
        time.sleep(0.3)
        check(open(marker).read().strip() == t["id"], "MATTERM_SESSION in the terminal is its id")
        seen = open(marker + ".env").read().strip()
        check(seen == "unix:path=/matterm-test-bus|", "the terminal has the session's D-Bus and no SSH_TTY: " + seen)
    check("pis-app-main\n" in run(attach, "--list", "--names").stdout, "--list --names: one name per line")
    nobody = subprocess.run([attach, "--attach", "nobody"], env=env, capture_output=True, text=True,
                            stdin=subprocess.DEVNULL, timeout=30)
    check(nobody.returncode == 1 and "nobody" in nobody.stderr, "--attach NAME that nobody has: exit code 1")
    killed = run(attach, "--kill", "pis-app-main")
    check(killed.returncode == 0, "--kill NAME ends it: " + killed.stderr)
    check(all(t["name"] != "pis-app-main" for t in json.loads(run(attach, "--list", "--json").stdout)),
          "and it is gone from the list when --kill returns")
    if mine:
        # Ended; the daemon may not have collected its exit status yet (a zombie for a moment).
        try:
            gone = open("/proc/%d/stat" % mine[0]["pid"]).read().rsplit(")", 1)[1].split()[0] == "Z"
        except OSError:
            gone = True
        check(gone, "its program has ended too")
    again = run(attach, "--kill", "pis-app-main")
    check(again.returncode == 1 and "no terminal" in again.stderr, "--kill of a name nobody has: exit code 1")
    shutil.rmtree(work, ignore_errors=True)
    # No terminal to ask on: nothing is stopped.
    s = run(attach, "--daemon-stop", stdin="y\n")
    check(s.returncode != 0 and "Not stopped" in s.stdout, "stop without a terminal to ask does nothing")
    check(sock in run(attach, "--daemon-list").stdout, "the daemon still runs")
    # With a terminal: answer y.
    pid, fd = pty.fork()
    if pid == 0:
        os.environ["XDG_RUNTIME_DIR"] = runtime
        os.execv(attach, [attach, "--daemon-stop"])
    time.sleep(0.8)
    asked = os.read(fd, 4000).decode()
    check("Stop the daemon on " + sock in asked and "terminals" in asked, "stop asks and names the terminals")
    os.write(fd, b"y\n")
    time.sleep(1.5)
    _, status = os.waitpid(pid, 0)
    check(os.WEXITSTATUS(status) == 0, "stop succeeded")
    check(run(attach, "--daemon-list").stdout.startswith("No daemon found") or "nothing listens" in run(attach, "--daemon-list").stdout,
          "the daemon is gone")
finally:
    subprocess.run([daemon, "--help"], capture_output=True)
    shutil.rmtree(runtime, ignore_errors=True)
sys.exit(0 if ok else 1)
