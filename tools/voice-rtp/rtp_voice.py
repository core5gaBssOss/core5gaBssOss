#!/usr/bin/env python3
"""RTP-like voice media for the voice E2E run (ADR-0745 phase 1). Python stdlib only.

SIMULATED MEDIA, NOT IMS: no SIP, no SDP, no P-CSCF, no codec. It sends what a G.711 call looks
like on the wire so the user plane and charging can be exercised: one UDP packet every 20 ms with
a 12-octet RTP header (RFC 3550 5.1: V=2, PT 0 = PCMU, sequence number +1, timestamp +160 per
packet at 8 kHz, one SSRC per call) and a 160-octet payload (20 ms of 8 kHz 8-bit samples; 0xFF,
PCMU silence). On the wire that is 172 octets of UDP payload, 200 octets of IPv4 packet.

The PCF's voice PCC rule (config/pcf.json, `permit out 17 from any 5004 to assigned`) matches
UDP with remote port 5004 and any UE address of the session, so `call` sends to <remote>:5004
from the UE's IMS PDU session and `sink` (on the N6 side) listens on 5004 and, with --echo, sends
every packet back to its source, so downlink media flows too.

  rtp_voice.py call --dev uesimtun1 --remote 192.0.2.10 [--duration 30] [--calls 1] [--gap 2]
  rtp_voice.py sink [--listen 0.0.0.0] [--port 5004] [--echo]

--dev binds the socket to the UE's TUN interface (SO_BINDTODEVICE, needs CAP_NET_RAW; UERANSIM's
nr-ue runs as root). Binding only a source address (--src) does not steer the packet into the
tunnel when the default route points elsewhere. `call` prints one JSON line per call.
"""
import argparse
import json
import random
import select
import socket
import struct
import sys
import time

RTP_HEADER = struct.Struct("!BBHII")
PT_PCMU = 0
PTIME_S = 0.020
SAMPLES_PER_PACKET = 160  # 20 ms at 8 kHz
PAYLOAD = bytes([0xFF]) * 160
MEDIA_PORT = 5004
SO_BINDTODEVICE = getattr(socket, "SO_BINDTODEVICE", 25)


def rtp_packet(seq, timestamp, ssrc, marker=False, payload=PAYLOAD):
    """RFC 3550 5.1 fixed header (no CSRC, no extension, no padding) + payload."""
    byte0 = 2 << 6  # V=2, P=0, X=0, CC=0
    byte1 = (0x80 if marker else 0) | PT_PCMU
    return RTP_HEADER.pack(byte0, byte1, seq & 0xFFFF, timestamp & 0xFFFFFFFF, ssrc) + payload


def parse_rtp(data):
    """(version, marker, payload_type, seq, timestamp, ssrc, payload_len) or None."""
    if len(data) < RTP_HEADER.size:
        return None
    b0, b1, seq, ts, ssrc = RTP_HEADER.unpack_from(data)
    return (b0 >> 6, bool(b1 & 0x80), b1 & 0x7F, seq, ts, ssrc, len(data) - RTP_HEADER.size)


def open_call_socket(dev=None, src=None):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    if dev:
        s.setsockopt(socket.SOL_SOCKET, SO_BINDTODEVICE, dev.encode() + b"\0")
    s.bind((src or "0.0.0.0", 0))
    s.setblocking(False)
    return s


def drain(sock, received, octets, wait=0.0):
    while True:
        r, _, _ = select.select([sock], [], [], wait)
        if not r:
            return received, octets
        try:
            data = sock.recv(2048)
        except OSError:
            return received, octets
        received += 1
        octets += len(data)
        wait = 0.0


def run_call(sock, remote, port, duration_s, clock=time.monotonic, sleep=time.sleep):
    ssrc = random.getrandbits(32)
    seq = random.getrandbits(16)
    ts = random.getrandbits(32)
    packets = int(round(duration_s / PTIME_S))
    sent = received = sent_octets = received_octets = 0
    start = clock()
    for i in range(packets):
        delay = start + i * PTIME_S - clock()
        if delay > 0:
            sleep(delay)
        pkt = rtp_packet(seq + i, ts + i * SAMPLES_PER_PACKET, ssrc, marker=(i == 0))
        try:
            sock.sendto(pkt, (remote, port))
            sent += 1
            sent_octets += len(pkt)
        except OSError:
            pass
        received, received_octets = drain(sock, received, received_octets)
    for _ in range(10):  # up to ~0.5 s for late echoes
        if received >= sent:
            break
        received, received_octets = drain(sock, received, received_octets, wait=0.05)
    return {"ssrc": ssrc, "packets_sent": sent, "octets_sent": sent_octets,
            "packets_received": received, "octets_received": received_octets,
            "duration_s": round(clock() - start, 3)}


def cmd_call(a):
    sock = open_call_socket(a.dev, a.src)
    for n in range(a.calls):
        result = run_call(sock, a.remote, a.port, a.duration)
        result.update({"call": n + 1, "dev": a.dev, "remote": f"{a.remote}:{a.port}"})
        print(json.dumps(result), flush=True)
        if n + 1 < a.calls:
            time.sleep(a.gap)
    return 0


def cmd_sink(a):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind((a.listen, a.port))
    packets = 0
    last = time.monotonic()
    while True:
        data, peer = s.recvfrom(2048)
        packets += 1
        if a.echo:
            s.sendto(data, peer)
        if time.monotonic() - last >= a.report:
            print(json.dumps({"sink_packets": packets}), flush=True)
            last = time.monotonic()


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = p.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("call")
    c.add_argument("--dev", help="UE TUN interface of the IMS PDU session (SO_BINDTODEVICE)")
    c.add_argument("--src", help="source address to bind (does not steer routing by itself)")
    c.add_argument("--remote", required=True, help="media endpoint on the N6 side")
    c.add_argument("--port", type=int, default=MEDIA_PORT)
    c.add_argument("--duration", type=float, default=30.0, help="seconds per call")
    c.add_argument("--calls", type=int, default=1)
    c.add_argument("--gap", type=float, default=2.0, help="seconds between calls")
    k = sub.add_parser("sink")
    k.add_argument("--listen", default="0.0.0.0")
    k.add_argument("--port", type=int, default=MEDIA_PORT)
    k.add_argument("--echo", action="store_true", help="send every packet back (downlink media)")
    k.add_argument("--report", type=float, default=10.0, help="seconds between counter lines")
    a = p.parse_args(argv)
    return cmd_call(a) if a.cmd == "call" else cmd_sink(a)


if __name__ == "__main__":
    sys.exit(main())
