#!/usr/bin/env python3
"""A stand-in for ssh in sshtunnel_test: no network, no sshd.

  fakessh.py [options] -- HOST COMMAND...   runs COMMAND with /bin/sh here, as the other computer's shell would
                                            (HOME is $FAKE_SSH_HOME; with $FAKE_SSH_DAEMON_ON_PATH, matterm-daemon is
                                            $FAKE_SSH_DAEMON; $FAKE_SSH_UNAME replaces what `uname -sm` says)
  fakessh.py [options] -N -L LOCAL:REMOTE -- HOST   listens on the Unix socket LOCAL and relays every
                                                      connection to the Unix socket REMOTE until killed
  fakessh.py -M -S CONTROL ... -N -L ...         the forward form above, also a master: CONTROL is a Unix socket
                                                that takes "forward SPEC"/"cancel SPEC" (SPEC 127.0.0.1:L:localhost:R)
                                                and relays TCP 127.0.0.1:L to localhost:R here
  fakessh.py -S CONTROL -O forward|cancel -L SPEC -- HOST   asks the master, as `ssh -O` does
Every call appends its arguments (one line, JSON) to $FAKE_SSH_LOG. $FAKE_SSH_FAIL makes the command form
fail with that message; $FAKE_SSH_NOFORWARD makes the forward form exit at once with that message;
$FAKE_SSH_DELAY (seconds) makes the command form wait before it does anything (a slow link).
$FAKE_SSH_DELAY_ENSURE and $FAKE_SSH_DELAY_FORWARD isolate the remote ensure-command
and local forwarding-setup boundaries (not real DNS/authentication substages).
"""
import json, os, signal, socket, sys, threading, select, time

args = sys.argv[1:]
log = os.environ.get("FAKE_SSH_LOG")
if log:
    with open(log, "a") as f:
        f.write(json.dumps(args) + "\n")

forward = None
control = None
operation = None
i = 0
host = None
command = []
while i < len(args):
    a = args[i]
    if a == "--":
        host = args[i + 1]
        command = args[i + 2:]
        break
    if a in ("-o", "-L", "-p", "-i", "-l", "-F", "-S", "-O"):
        if a == "-L":
            forward = args[i + 1]
        elif a == "-S":
            control = args[i + 1]
        elif a == "-O":
            operation = args[i + 1]
        i += 2
        continue
    i += 1

if operation is not None:
    c = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    try:
        c.connect(control)
    except OSError as e:
        sys.stderr.write("Control socket connect(%s): %s\n" % (control, e.strerror))
        sys.exit(255)
    c.sendall(("%s %s\n" % (operation, forward)).encode())
    answer = c.makefile().readline().strip()
    if answer != "ok":
        sys.stderr.write(answer + "\n")
        sys.exit(255)
    sys.exit(0)

if forward is None:
    if "--ensure" in command and os.environ.get("FAKE_SSH_DELAY_ENSURE"):
        time.sleep(float(os.environ["FAKE_SSH_DELAY_ENSURE"]))
    if os.environ.get("FAKE_SSH_DELAY"):
        time.sleep(float(os.environ["FAKE_SSH_DELAY"]))
    if os.environ.get("FAKE_SSH_FAIL"):
        sys.stderr.write(os.environ["FAKE_SSH_FAIL"] + "\n")
        sys.exit(255)
    if command and command[0] == "matterm-daemon" and os.environ.get("FAKE_SSH_DAEMON_ON_PATH"):
        os.execv(os.environ["FAKE_SSH_DAEMON"], [os.environ["FAKE_SSH_DAEMON"]] + command[1:])
    # Anything else: what the other computer's shell would do with the joined command line.
    line = " ".join(command)
    if os.environ.get("FAKE_SSH_UNAME"):
        line = line.replace("uname -sm", 'echo "%s"' % os.environ["FAKE_SSH_UNAME"])
    env = dict(os.environ)
    if os.environ.get("FAKE_SSH_HOME"):
        env["HOME"] = os.environ["FAKE_SSH_HOME"]
    env.pop("FAKE_SSH_DAEMON", None)
    os.execve("/bin/sh", ["sh", "-c", line], env)

if os.environ.get("FAKE_SSH_NOFORWARD"):
    sys.stderr.write(os.environ["FAKE_SSH_NOFORWARD"] + "\n")
    sys.exit(255)

if os.environ.get("FAKE_SSH_DELAY_FORWARD"):
    time.sleep(float(os.environ["FAKE_SSH_DELAY_FORWARD"]))
local, remote = forward.split(":", 1)
try:
    os.unlink(local)
except FileNotFoundError:
    pass
server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
server.bind(local)
server.listen(16)
signal.signal(signal.SIGTERM, lambda *_: os._exit(0))

def relay(a, b):
    try:
        while True:
            r, _, _ = select.select([a, b], [], [])
            for s in r:
                data = s.recv(65536)
                if not data:
                    return
                (b if s is a else a).sendall(data)
    except OSError:
        pass
    finally:
        a.close(); b.close()

listeners = {}

def tcp_forward(spec):
    _, lport, rhost, rport = spec.split(":")
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)  # As ssh does.
    try:
        s.bind(("127.0.0.1", int(lport)))
    except OSError:
        s.close()
        return "bind [127.0.0.1]:%s: Address already in use" % lport
    s.listen(16)
    listeners[spec] = s
    def serve():
        while True:
            try:
                c, _ = s.accept()
            except OSError:
                return
            r = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            try:
                r.connect(("127.0.0.1", int(rport)))
            except OSError:
                c.close(); continue
            threading.Thread(target=relay, args=(c, r), daemon=True).start()
    threading.Thread(target=serve, daemon=True).start()
    return "ok"

def mux(m):
    while True:
        c, _ = m.accept()
        line = c.makefile().readline().split()
        if len(line) == 2 and line[0] == "forward":
            answer = tcp_forward(line[1])
        elif len(line) == 2 and line[0] == "cancel" and line[1] in listeners:
            l = listeners.pop(line[1])
            l.shutdown(socket.SHUT_RDWR)  # Wakes the accept() of serve(), so the port is free at once.
            l.close()
            answer = "ok"
        else:
            answer = "mux_client_forward: forwarding request failed"
        c.sendall((answer + "\n").encode())
        c.close()

if control is not None and "-M" in args:
    try:
        os.unlink(control)
    except FileNotFoundError:
        pass
    master = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    master.bind(control)
    master.listen(4)
    threading.Thread(target=mux, args=(master,), daemon=True).start()

while True:
    c, _ = server.accept()
    r = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    try:
        r.connect(remote)
    except OSError:
        c.close(); continue
    threading.Thread(target=relay, args=(c, r), daemon=True).start()
