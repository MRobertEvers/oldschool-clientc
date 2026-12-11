#!/usr/bin/env python3
"""`make -C src test-os1-e2e`'s driver: start the osrs1 test server on a free
port with every packet it implements scripted (--script all), run the client
harness (src/net/test/os1_e2e_client.c) against it, then read the server's log
for the client packets the harness sent, decoded by name.

    tools/os1_dummy_server/run_e2e.py <os1_e2e_client binary>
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


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    client = sys.argv[1]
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
        if got != want:
            sys.exit("os1-e2e: the server sent %d decodable packets, the client decoded %d"
                     % (want, got))
        print("os1-e2e: %d packets sent, %d decoded, %d framed and dropped (%s)"
              % (sum(sent.values()), got, sum(sent.get(n, 0) for n in FRAMED_NOT_DECODED),
                 ", ".join(FRAMED_NOT_DECODED)))
        print("os1-e2e: PASS")


if __name__ == "__main__":
    main()
