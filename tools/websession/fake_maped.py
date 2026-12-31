#!/usr/bin/env python3
"""A stand-in for `torirsmaped --revconfig <w>` in test_websession.py: takes
the same arguments, writes the port file (or `<port-file>.refused` when
FAKE_MAPED_REFUSE says why) and build/sessions/<w>/session.json as the real
one does, and echoes every byte a connection sends (the maped wire's place)."""

import json
import os
import socket
import sys
import threading


def main(argv):
    opts = {}
    i = 0
    while i < len(argv):
        if argv[i].startswith("--") and i + 1 < len(argv) and not argv[i + 1].startswith("--"):
            opts[argv[i]] = argv[i + 1]
            i += 2
        else:
            i += 1
    port_file = opts["--port-file"]
    world = opts["--revconfig"]
    repo = opts["--repo-root"]
    refuse = os.environ.get("FAKE_MAPED_REFUSE")
    if refuse:
        with open(port_file + ".refused", "w") as f:
            f.write(refuse + "\n")
        return 3
    listener = socket.socket()
    listener.bind(("127.0.0.1", 0))
    listener.listen(8)
    port = listener.getsockname()[1]
    folder = os.path.join(repo, "build", "sessions", world)
    os.makedirs(folder, exist_ok=True)
    with open(os.path.join(folder, "session.json"), "w") as f:
        json.dump({"version": 1, "world": world,
                   "content_root": os.path.realpath(opts["--content-dir"]).replace("\\", "/"),
                   "repo_root": repo, "session_dir": folder, "read_only": False,
                   "pids": {"torirsmaped": os.getpid(), "torirsserver": 0},
                   "ports": {"maped": port, "game": 0, "js5": 0, "io": 0, "debug": 0},
                   "debug": {"host": "127.0.0.1", "port": 0, "token": "f" * 64},
                   "pair_generation": 0, "server": "building"}, f)
    with open(port_file, "w") as f:
        f.write("%d\n" % port)

    def echo(conn):
        while True:
            data = conn.recv(65536)
            if not data:
                break
            conn.sendall(data)
        conn.close()

    while True:
        conn, _ = listener.accept()
        threading.Thread(target=echo, args=(conn,), daemon=True).start()


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
