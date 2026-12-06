#!/usr/bin/env python3
"""Tests for rtp_voice.py: RTP framing (RFC 3550 5.1), 20 ms pacing, and a loopback call with an
echoing sink. No root, no TUN."""
import socket
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).parent
sys.path.insert(0, str(HERE))
import rtp_voice as r  # noqa: E402

fails = 0


def expect(name, cond):
    global fails
    print(("ok   " if cond else "FAIL ") + name)
    fails += 0 if cond else 1


pkt = r.rtp_packet(0xFFFF, 0xFFFFFF60, 0x01020304, marker=True)
expect("packet is 12-octet header + 160-octet payload", len(pkt) == 172)
expect("V=2, no P/X/CC", pkt[0] == 0x80)
expect("marker set, PT 0 (PCMU)", pkt[1] == 0x80)
expect("sequence big-endian", pkt[2:4] == b"\xff\xff")
expect("timestamp big-endian", pkt[4:8] == b"\xff\xff\xff\x60")
expect("SSRC", pkt[8:12] == b"\x01\x02\x03\x04")
expect("payload is PCMU silence", pkt[12:] == b"\xff" * 160)
p2 = r.rtp_packet(0x10000, 0x100000000, 7)
expect("sequence and timestamp wrap", r.parse_rtp(p2)[3] == 0 and r.parse_rtp(p2)[4] == 0)
expect("no marker on later packets", r.parse_rtp(p2)[1] is False)
expect("short datagram is not RTP", r.parse_rtp(b"\x80\x00") is None)

# Pacing: a 1 s call is 50 packets whose timestamps step by 160 and sequence by 1.
sent = []


class FakeSock:
    def sendto(self, data, addr):
        sent.append(data)

    def recv(self, n):
        raise BlockingIOError


now = [0.0]
real_select = r.select.select
r.select.select = lambda rl, wl, xl, t=0: ([], [], [])
result = r.run_call(FakeSock(), "192.0.2.1", 5004, 1.0,
                    clock=lambda: now[0], sleep=lambda d: now.__setitem__(0, now[0] + d))

r.select.select = real_select
expect("1 s call = 50 packets of 20 ms", result["packets_sent"] == 50 and len(sent) == 50)
h = [r.parse_rtp(x) for x in sent]
expect("sequence +1 per packet", all((h[i + 1][3] - h[i][3]) & 0xFFFF == 1 for i in range(49)))
expect("timestamp +160 per packet",
       all((h[i + 1][4] - h[i][4]) & 0xFFFFFFFF == 160 for i in range(49)))
expect("one SSRC per call", len({x[5] for x in h}) == 1)
expect("marker only on the first packet", h[0][1] and not any(x[1] for x in h[1:]))
expect("octets counted", result["octets_sent"] == 50 * 172)

# Loopback: sink --echo on 127.0.0.1; a short real call gets its packets back.
probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
probe.bind(("127.0.0.1", 0))
port = probe.getsockname()[1]
probe.close()
sink = subprocess.Popen([sys.executable, str(HERE / "rtp_voice.py"), "sink", "--listen",
                         "127.0.0.1", "--port", str(port), "--echo", "--report", "100"])
try:
    time.sleep(0.5)
    sock = r.open_call_socket(src="127.0.0.1")
    res = r.run_call(sock, "127.0.0.1", port, 0.4)
    expect("loopback call sent 20 packets", res["packets_sent"] == 20)
    expect("echo sink returned them (downlink)", res["packets_received"] == 20)
finally:
    sink.terminate()
    sink.wait(timeout=5)

print(f"{fails} failure(s)")
sys.exit(1 if fails else 0)
