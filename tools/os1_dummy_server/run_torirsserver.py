#!/usr/bin/env python3
"""`make -C src test-os1-torirsserver`'s driver: this repo's own game server
(torirsserver --rev osrs1 over cache.osrs1) against the rev-1 client harness
(src/net/test/os1_e2e_client.c --torirsserver), over real sockets.

    tools/os1_dummy_server/run_torirsserver.py <torirsserver> <os1_e2e_client>

The server runs on a free port in a scratch working directory with its own
saves and account files, in development mode (no password check), and a new
character starts in Lumbridge (TORIRSSERVER_TUTORIAL_HOME, unless set).
OS1_TORIRSSERVER_LOG=<file> keeps the server's whole log;
OS1_E2E_LOGOUT_COM=<iface>:<com> names the logout button to press. Content
comes from the same variables the server reads (TORIRSSERVER_CONTENT,
TORIRSSERVER_SCRIPTS, TORIRSSERVER_PACK_DIR); TORIRSSERVER_CONTENT defaults to
<repo>/OSRS-Content/osrs-content, the others to the server's defaults under it.
The cache is <repo>/cache.osrs1 (tools/fetch_cache_osrs1.sh) unless
TORIRSSERVER_CACHE names another.

Passes when the harness passes (login reply 2, REBUILD_NORMAL first and at the
spawn, PLAYER_INFO/NPC_INFO read exactly, a walk arrives, the logout button
gets LOGOUT and a closed socket) and the server's log shows the session's
packets in and the session ended, with no inbound desync. The server's
"cannot carry" drop table for the session is printed either way: it is the
list of what the world tried to say that this client has no packet for.
"""

import os
import re
import socket
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))

# torirs_server_session.c's key: the public half the harness encrypts with.
RSA_EXP = "10001"
RSA_MOD = (
    "c30fcbc01e071ff224ea1a6508052d1140f87abaf8f40f7004efa59926708e5d99e2bc832fdca8276482dd0d6"
    "90f644156850f47886f8032b3e9aa52508d24e8c9b7c50b8d8b8716fb8c3993bb6ce15e2124883edb7aaa7241"
    "a8b530f806c61cd1345879413fc105980a4f5fcdb3f0d743b14b16228b4d1496c83d3755a78a19")

# The content's logout button: the 243 tree's logout:logout (interface 182,
# component 8) by default. The OS1 world's own content (the files its lists
# name, booted from the OS1 server cache) binds OS1's button, interface 182
# component 6: OS1_E2E_LOGOUT_COM=182:6. A new character there starts on
# Tutorial Island unless TORIRSSERVER_TUTORIAL_HOME says otherwise; with the
# design panel open, its logout button does nothing, as in 2013.
LOGOUT_COM = (182 << 16) | 8


def logout_com():
    text = os.environ.get("OS1_E2E_LOGOUT_COM")
    if not text:
        return LOGOUT_COM
    iface, _, com = text.partition(":")
    return (int(iface) << 16) | int(com)

# What the server must have read from the harness, by the rev-1 table's name
# (3rd/rsprot/spec/tables/osrs1.ini), as TORIRSSERVER_TRACE_IN prints it.
WANT_IN = ("MAP_BUILD_COMPLETE", "MOVE_GAMECLICK", "CLIENT_CHEAT", "NO_TIMEOUT", "IF_BUTTON")


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    server_bin = os.path.abspath(sys.argv[1])
    client_bin = os.path.abspath(sys.argv[2])
    port = free_port()
    with tempfile.TemporaryDirectory(prefix="os1-torirsserver-") as tmp:
        log_path = os.path.join(tmp, "server.log")
        env = dict(os.environ)
        cache = env.get("TORIRSSERVER_CACHE", os.path.join(ROOT, "cache.osrs1"))
        if not os.path.isfile(os.path.join(cache, "main_file_cache.dat2")):
            sys.exit("os1-torirsserver: no OS1 cache at %s -- run tools/fetch_cache_osrs1.sh "
                     "(OpenRS2 #241), or set TORIRSSERVER_CACHE" % cache)
        # The server runs in a scratch directory, where its relative default
        # content path names nothing: the tree beside this checkout, as `make`
        # uses, unless the caller names another.
        env.setdefault("TORIRSSERVER_CONTENT", os.path.join(ROOT, "OSRS-Content", "osrs-content"))
        env.update({
            "TORIRSSERVER_REV": "osrs1",
            "TORIRSSERVER_CACHE": cache,
            "TORIRSSERVER_CACHE_REVISION": "1",
            "TORIRSSERVER_SAVES": os.path.join(tmp, "saves"),
            "TORIRSSERVER_DEV": "1",
            "TORIRSSERVER_TRACE_IN": "1",
            "TORIRS_STDERR_UNBUFFERED": "1",
            # A new character starts in Lumbridge (the home tile) rather than
            # on Tutorial Island, unless the caller says otherwise.
            "TORIRSSERVER_TUTORIAL_HOME": env.get("TORIRSSERVER_TUTORIAL_HOME", "3222,3218"),
        })
        os.makedirs(env["TORIRSSERVER_SAVES"])
        for key in ("TORIRSSERVER_CONTENT", "TORIRSSERVER_SCRIPTS", "TORIRSSERVER_PACK_DIR"):
            if key in env:
                env[key] = os.path.abspath(env[key])
        with open(log_path, "w") as log:
            server = subprocess.Popen([server_bin, str(port)], cwd=tmp, env=env,
                                      stdout=log, stderr=subprocess.STDOUT)
        rc = 1
        out = ""
        try:
            deadline = time.time() + 300
            while "listening on" not in open(log_path, errors="replace").read():
                if server.poll() is not None or time.time() > deadline:
                    sys.stdout.write(open(log_path, errors="replace").read()[-4000:])
                    sys.exit("os1-torirsserver: the server did not start")
                time.sleep(0.2)
            run = subprocess.run([client_bin, "--torirsserver", str(port), RSA_EXP, RSA_MOD,
                                  str(logout_com())],
                                 timeout=180, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                 universal_newlines=True)
            rc = run.returncode
            out = run.stdout
            sys.stdout.write(out)
            # The session's end (and its drop table) is printed when the world
            # removes the player, a tick or two after the socket closes.
            deadline = time.time() + 15
            while "ended" not in open(log_path, errors="replace").read():
                if time.time() > deadline:
                    break
                time.sleep(0.2)
        finally:
            server.terminate()
            try:
                server.wait(timeout=30)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait()
        text = open(log_path, errors="replace").read()
        keep = os.environ.get("OS1_TORIRSSERVER_LOG")
        if keep:
            with open(keep, "w") as f:
                f.write(text)

    print("--- torirsserver (osrs1): login, inbound, drops ---")
    shown = 0
    for line in text.splitlines():
        if re.search(r"listening on|wire osrs1|login user|osrs1 <- |<- op |dropped|"
                     r"cannot carry|^torirsserver:\s{2,}\S+\s+\d+$|session '.*' ended|since boot|"
                     r"rsa|RSA|refused|desync|out of step|map keys", line):
            print(line)
            shown += 1
    if rc != 0:
        print("--- server log tail ---")
        print("\n".join(text.splitlines()[-60:]))
        sys.exit("os1-torirsserver: the client harness failed (%d)" % rc)
    missing = [n for n in WANT_IN if not re.search(r"<- op +\d+ %s " % n, text)]
    if missing:
        sys.exit("os1-torirsserver: the server's log never named %s" % ", ".join(missing))
    if re.search(r"out of step|stream lost|unknown opcode", text):
        sys.exit("os1-torirsserver: the server's reader lost the client's stream")
    if "no engine input" in text:
        print("os1-torirsserver: note: the harness sent an opcode the engine has no input for")
    print("os1-torirsserver: PASS")


if __name__ == "__main__":
    main()
