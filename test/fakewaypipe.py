#!/usr/bin/env python3
"""A stand-in for waypipe in sshtunnel_test: no Wayland, it only relays connections, as waypipe does
with the Wayland protocol inside them.

  fakewaypipe.py --socket S client               listens on the Unix socket S; every connection is relayed
                                                 to the compositor at $WAYLAND_DISPLAY
  fakewaypipe.py --socket S server -- COMMAND... makes a display socket wayland-fake-<pid> in
                                                 $XDG_RUNTIME_DIR, runs COMMAND with WAYLAND_DISPLAY set to its
                                                 name, relays every connection to it to S; ends with COMMAND
"""
import os, signal, socket, subprocess, sys, threading, select

args = sys.argv[1:]
path = args[args.index("--socket") + 1]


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


def serve(listener, target):
    while True:
        c, _ = listener.accept()
        r = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        try:
            r.connect(target())
        except OSError:
            c.close(); continue
        threading.Thread(target=relay, args=(c, r), daemon=True).start()


def display_path(name):
    return name if name.startswith("/") else os.path.join(os.environ["XDG_RUNTIME_DIR"], name)


signal.signal(signal.SIGTERM, lambda *_: os._exit(0))
if "client" in args:
    listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    listener.bind(path)
    listener.listen(16)
    serve(listener, lambda: display_path(os.environ["WAYLAND_DISPLAY"]))
else:
    command = args[args.index("--") + 1:]
    name = "wayland-fake-%d" % os.getpid()
    listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    listener.bind(display_path(name))
    listener.listen(16)
    threading.Thread(target=serve, args=(listener, lambda: path), daemon=True).start()
    env = dict(os.environ, WAYLAND_DISPLAY=name)
    code = subprocess.call(command, env=env)
    os.unlink(display_path(name))
    sys.exit(code)
