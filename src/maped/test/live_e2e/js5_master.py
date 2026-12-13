#!/usr/bin/env python3
"""The JS5 master index (archive 255, group 255) a server serves, as hex.

    js5_master.py <host> <port> <revision>

Speaks what a client speaks: the handshake (15, the revision, four zero
seeds), then one urgent request for 255/255, and reads the answer out of its
512-byte blocks. The world end to end (run.sh) asks the game port and a
js5_server started on a generation's client cache, and compares: a world's
game server serves the client cache of the generation it runs.
Prints the hex on stdout; exit 1 with the reason on stderr.
"""
import socket
import struct
import sys


def recv_exact(sock, count):
    data = b""
    while len(data) < count:
        chunk = sock.recv(count - len(data))
        if not chunk:
            raise EOFError("the server closed after %d of %d byte(s)" % (len(data), count))
        data += chunk
    return data


def main():
    host, port, revision = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
    with socket.create_connection((host, port), timeout=20) as sock:
        sock.sendall(struct.pack(">BI4I", 15, revision, 0, 0, 0, 0))
        status = recv_exact(sock, 1)[0]
        if status != 0:
            sys.stderr.write("js5: handshake status %d\n" % status)
            return 1
        sock.sendall(struct.pack(">BBH", 1, 255, 255))
        head = recv_exact(sock, 3)
        if head != b"\xff\x00\xff":
            sys.stderr.write("js5: answer for %r, not 255/255\n" % head)
            return 1
        position = 3
        body = b""
        wanted = 5
        while len(body) < wanted:
            if position % 512 == 0:
                marker = recv_exact(sock, 1)
                position += 1
                if marker != b"\xff":
                    sys.stderr.write("js5: block marker %r\n" % marker)
                    return 1
            take = min(512 - position % 512, wanted - len(body))
            body += recv_exact(sock, take)
            position += take
            if len(body) == 5 and wanted == 5:
                wanted = 5 + struct.unpack(">I", body[1:5])[0]
    print(body.hex())
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, EOFError) as error:
        sys.stderr.write("js5: %s\n" % error)
        sys.exit(1)
