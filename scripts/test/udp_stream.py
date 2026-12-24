#!/usr/bin/env python3
"""Numbered UDP packets at a steady rate, and what became of them (ADR-0882).

send <source address> <destination> <port> <packets> <packets per second> <octets>
receive <address> <port> <packets sent>     ends 1.5 s after the last packet; prints one JSON line
"""
import json
import socket
import struct
import sys
import time


def send(source, destination, port, packets, rate, octets):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind((source, 0))
    fill = bytes(octets - 4)
    start = time.monotonic()
    for n in range(packets):
        wait = start + n / rate - time.monotonic()
        if wait > 0:
            time.sleep(wait)
        s.sendto(struct.pack("!I", n) + fill, (destination, port))


def receive(address, port, sent):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4 << 20)
    s.bind((address, port))
    s.settimeout(15)
    seen, twice, late, highest, last, gap, gap_at = set(), 0, 0, -1, None, 0.0, 0
    try:
        while True:
            n = struct.unpack("!I", s.recv(2048)[:4])[0]
            now = time.monotonic()
            s.settimeout(1.5)
            if last is not None and now - last > gap:
                gap, gap_at = now - last, n
            last = now
            twice += n in seen
            late += n < highest
            highest = max(highest, n)
            seen.add(n)
    except socket.timeout:
        pass
    print(json.dumps({"received": len(seen), "lost": sent - len(seen), "twice": twice,
                      "out_of_order": late, "longest_gap_ms": round(gap * 1000, 1), "gap_at": gap_at}))


if __name__ == "__main__":
    a = sys.argv[2:]
    if sys.argv[1] == "send":
        send(a[0], a[1], *map(int, a[2:]))
    else:
        receive(a[0], int(a[1]), int(a[2]))
