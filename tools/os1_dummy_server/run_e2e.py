#!/usr/bin/env python3
"""`make -C src test-os1-e2e`'s driver: start the osrs1 test server on a free
port with every packet it implements scripted (--script all), run the client
harness (src/net/test/os1_e2e_client.c) against it, then read the server's log
for the client packets the harness sent, decoded by name.

    tools/os1_dummy_server/run_e2e.py <os1_e2e_client binary> [<js5_server binary>]

With the second argument it also runs the harness's JS5 half against this
repo's own JS5 server (src/js5/server) serving cache.osrs1 as revision 1.
"""

import json
import os
import re
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
SERVER = os.path.join(HERE, "os1_dummy_server.py")
ROOT = os.path.dirname(os.path.dirname(HERE))
TABLE = os.path.join(ROOT, "3rd", "rsprot", "spec", "tables", "osrs1.ini")
EXEC = os.path.join(ROOT, "src", "net", "rev", "osrs1", "osrs1_exec.c")
PKTNAMES = os.path.join(ROOT, "src", "net", "rev", "pktnames.h")

RSA_EXP = "10001"
RSA_MOD = (
    "9c9504b9378b918e8dba9a3cf1fe6efe983d6c42524c50f21ae00e26a25539521f89cc97"
    "5689c3dee408cc640da0c187f13afa1d87181a1e50d93ab4f74205d650840a2a60e3d429"
    "f54ace13ec25ea57bcfb9ac4c08a123f6550e7b1512ba7094b6b73d76de469c2ed2a6c31"
    "7e068b0d134aaa015b46bfad2e45be52a5b6fc53")

# What the server must have read from the client, by name.
WANT_FROM_CLIENT = ("MAP_BUILD_COMPLETE", "MOVE_GAMECLICK", "CLIENT_CHEAT", "NO_TIMEOUT")

# Server packets the osrs1 executor frames and drops: no counterpart in this
# client (src/net/rev/osrs1/osrs1_exec.c's header lists them). Everything else
# the server sent must come out of the client's queue, one for one.
FRAMED_NOT_DECODED = ("UNKNOWN_141", "UPDATE_UID192", "TELEPORT")


def pkt_enum_value(name):
    enum = re.search(r"enum GameProtoPktName\s*\{(.*?)\};", open(PKTNAMES).read(), re.S).group(1)
    enum = re.sub(r"/\*.*?\*/", "", enum, flags=re.S)
    return [n.split("=")[0].strip() for n in enum.split(",") if n.strip()].index(name)


def pkt_name_values():
    """Server prot name -> the GameProtoPktName value the client queues it
    under: its opcode (osrs1.ini), the executor's name for that opcode
    (osrs1_exec.c's k_in_name) and that name's place in pktnames.h's enum."""
    opcode = {}
    section = None
    for line in open(TABLE):
        line = line.split(";")[0].strip()
        if line.startswith("["):
            section = line
        elif section == "[server]" and "=" in line:
            name, rest = line.split("=", 1)
            opcode[name.strip()] = int(rest.split()[0])
    executor = open(EXEC).read()
    table = re.search(r"k_in_name\[[^]]*\]\s*=\s*\{(.*?)\};", executor, re.S).group(1)
    queued = {int(op): pkt for op, pkt in re.findall(r"\[(\d+)\]\s*=\s*(PKT_NAME_\w+)", table)}
    return {name: pkt_enum_value(queued[op]) for name, op in opcode.items() if op in queued}


def free_port():
    import socket
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def js5_against_real_server(client, js5_server):
    """The JS5 half against src/js5/server: --revision 1 over cache.osrs1."""
    port = free_port()
    server = subprocess.Popen([js5_server, "--cache", os.path.join(ROOT, "cache.osrs1"),
                               "--revision", "1", "--bind", "127.0.0.1", "--port", str(port)],
                              stderr=subprocess.PIPE, universal_newlines=True)
    try:
        deadline = time.time() + 30
        import socket
        while True:
            try:
                socket.create_connection(("127.0.0.1", port), timeout=1).close()
                break
            except OSError:
                if server.poll() is not None or time.time() > deadline:
                    sys.exit("os1-e2e: js5_server did not start")
                time.sleep(0.1)
        run = subprocess.run([client, "--js5-only", str(port)], timeout=60,
                             stdout=subprocess.PIPE, universal_newlines=True)
        sys.stdout.write(run.stdout)
        if run.returncode != 0:
            sys.exit("os1-e2e: the JS5 half failed against js5_server (%d)" % run.returncode)
        print("os1-e2e: JS5 against src/js5/server (cache.osrs1, revision 1): PASS")
    finally:
        server.terminate()
        server.wait(timeout=10)


def main():
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    client = sys.argv[1]
    if len(sys.argv) == 3:
        js5_against_real_server(client, sys.argv[2])
    with tempfile.TemporaryDirectory(prefix="os1-e2e-") as tmp:
        ready = os.path.join(tmp, "port")
        log = os.path.join(tmp, "server.log")
        server = subprocess.Popen([sys.executable, "-I", SERVER, "--port", "0", "--script", "all",
                                   "--ticks", "10", "--log", log, "--ready-file", ready])
        try:
            deadline = time.time() + 30
            while not os.path.exists(ready):
                if server.poll() is not None or time.time() > deadline:
                    sys.exit("os1-e2e: the server did not start")
                time.sleep(0.05)
            port = open(ready).read().strip()
            run = subprocess.run([client, port, RSA_EXP, RSA_MOD], timeout=120,
                                 stdout=subprocess.PIPE, universal_newlines=True)
            rc = run.returncode
            sys.stdout.write(run.stdout)
            time.sleep(0.3)
        finally:
            server.terminate()
            server.wait(timeout=10)
        text = open(log).read()
        print("--- server log (client packets and summary) ---")
        for line in text.splitlines():
            if line.startswith(("client", "login", "js5", "game")):
                print(line)
        if rc != 0:
            sys.exit("os1-e2e: the client harness failed (%d)" % rc)
        missing = [n for n in WANT_FROM_CLIENT if ("client -> %s " % n) not in text]
        if missing:
            sys.exit("os1-e2e: the server never read %s" % ", ".join(missing))
        if "unknown opcode" in text or "stream lost" in text:
            sys.exit("os1-e2e: the client's packets desynchronised the server's reader")
        sent = json.loads(re.search(r"^game: \d+ ticks; sent (.*)$", text, re.M).group(1))
        want = sum(n for name, n in sent.items() if name not in FRAMED_NOT_DECODED)
        got = int(re.search(r"(\d+) packets decoded", run.stdout).group(1))
        # One for one by name: a packet the executor refused (a layout that
        # does not fit its bytes) is dropped by the net layer, and a total
        # alone can hide it behind another packet counted twice.
        values = pkt_name_values()
        queued = {int(v): int(n) for v, n in re.findall(r"PKT_NAME\s+(\d+) x(\d+)", run.stdout)}
        expect = {}
        for name, n in sent.items():
            if name not in FRAMED_NOT_DECODED:
                expect[values[name]] = expect.get(values[name], 0) + n
        names = {v: n for n, v in values.items()}
        # The login reply's slot, queued by net.c itself (no packet carries it
        # at rev 1): UPDATE_PID once.
        pid = pkt_enum_value("PKT_NAME_UPDATE_PID")
        expect[pid] = expect.get(pid, 0) + 1
        names[pid] = "UPDATE_PID (from the login reply)"
        want += 1
        wrong = ["%s sent %d, decoded %d" % (names[v], n, queued.get(v, 0))
                 for v, n in sorted(expect.items()) if queued.get(v, 0) != n]
        wrong += ["%s decoded %d, never sent" % (names.get(v, v), n)
                  for v, n in sorted(queued.items()) if v not in expect]
        if wrong or got != want:
            sys.exit("os1-e2e: the server sent %d decodable packets, the client decoded %d:\n  %s"
                     % (want, got, "\n  ".join(wrong)))
        print("os1-e2e: %d packets sent, %d decoded (and UPDATE_PID from the login reply), "
              "%d framed and dropped (%s), every name one for one"
              % (sum(sent.values()), got - 1, sum(sent.get(n, 0) for n in FRAMED_NOT_DECODED),
                 ", ".join(FRAMED_NOT_DECODED)))
        print("os1-e2e: PASS")


if __name__ == "__main__":
    main()
