#!/usr/bin/env python3
"""Free loopback ports for a test harness that must name its ports up front.

    python3 tools/free_ports.py [count]        prints `count` ports (default 1), one per line

A test server that can bind port 0 and publish what it got (torirsmaped
--port-file, a session's ports.ini) should do that instead. This is for the
rest: a harness that hands a port to a server it starts later, or bakes one
into a manifest.

Why not a fixed block, and why not port 0 then close: both land in the
platform's EPHEMERAL range on Linux (32768-60999), where every port-0 bind and
every outgoing connection of every other test draws from. Fixed blocks there
collided ("torirsmaped: bind 127.0.0.1:47114: Address already in use" with four
slow targets at once), and a port taken from 0 and released is handed out
again. So the ports come from BELOW every platform's ephemeral range
(Linux 32768+, Windows 49152+, macOS 49152+), where nothing allocates
implicitly, start at a random place so two harnesses picking at once rarely
meet, and each is checked by binding it (a port another fixed user holds, or
one Windows reserves, fails the bind and is skipped).
"""

from __future__ import annotations

import random
import socket
import sys

LOW = 20000
HIGH = 32000   # below Linux's ip_local_port_range (32768) and Windows' 49152


def bindable(port: int) -> bool:
    """1 when nothing listens on or holds 127.0.0.1:port now."""
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    try:
        # No SO_REUSEADDR: a port in TIME_WAIT is a port someone just used.
        s.bind(("127.0.0.1", port))
        return True
    except OSError:
        return False
    finally:
        s.close()


def free_block(count: int, start: int | None = None, contiguous: bool = False) -> list[int]:
    """`count` bindable ports below the ephemeral ranges. `start`: where to
    begin looking, between LOW and HIGH (default random); `contiguous`: a run
    of consecutive ports (a harness that takes base, base+1, ...)."""
    assert count >= 1
    assert start is None or LOW <= start < HIGH
    span = HIGH - LOW
    first = start if start is not None else LOW + random.randrange(span)
    got: list[int] = []
    for i in range(span):
        port = LOW + (first - LOW + i) % span
        if contiguous and got and port != got[-1] + 1:
            got = []
        if bindable(port):
            got.append(port)
            if len(got) == count:
                return got
        elif contiguous:
            got = []
    raise SystemExit(f"free_ports: no {count} free port(s) between {LOW} and {HIGH}")


def main() -> int:
    count = int(sys.argv[1]) if len(sys.argv) > 1 else 1
    for port in free_block(count):
        print(port)
    return 0


if __name__ == "__main__":
    sys.exit(main())
