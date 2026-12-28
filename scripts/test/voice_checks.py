#!/usr/bin/env python3
"""What voice-in-containers.sh checks after the call: the sound, IPsec, the charging records, the balances and the bills.

voice_checks.py <core> <postgres> <doris> <certs> <output dir> <start of the test> <seconds> <supi a> <supi b>
"""
import re
import sys
import time
from decimal import Decimal

from ledger import Ledger, check, finish, run

CORE, PG, DORIS, CERTS, OUT, SINCE, SECONDS, SUPI_A, SUPI_B = sys.argv[1:]
PRICE = {1: Decimal(1) / 100_000_000, 2: Decimal("0.10") / 1_000_000, 12: Decimal("0.02") / 60}  # EUR per octet or second
ledger = Ledger(CORE, PG, DORIS, CERTS, SINCE)

# The sound. Every 5 ms piece of what a phone received must be in what the other one played.
for me, other in (("a", "b"), ("b", "a")):
    played = open(f"{OUT}/speech-{other}.alaw", "rb").read() * 2
    heard = open(f"{OUT}/heard-{me}-rx.alaw", "rb").read()
    pieces = [heard[i:i + 40] for i in range(0, len(heard) - 39, 40)]
    right = sum(p in played for p in pieces) / max(len(pieces), 1)
    check(f"phone {me} hears phone {other}", right > 0.98 and len(heard) >= 8000 * (float(SECONDS) - 1),
          f"{right:.1%} of {len(heard) / 8000:.1f} s")

clear = run(["docker", "exec", CORE, "tcpdump", "-nr", "/out/gm.pcap", "net 10.46.0.0/16 and (tcp or udp) and portrange 5000-6000"])
esp = run(["docker", "exec", CORE, "tcpdump", "-nr", "/out/gm.pcap", "net 10.46.0.0/16 and esp"])
invites = run(["docker", "exec", CORE, "sh", "-c", "tcpdump -Anr /out/gm.pcap 'net 10.46.0.0/16' 2>/dev/null | grep -c 'INVITE sip' || true"])
check("the call's signalling is encrypted", esp.count("\n") > 20 and invites.strip() == "0",
      f"{esp.count(chr(10))} ESP packets, {clear.count(chr(10))} others (the first REGISTER), {invites.strip()} readable INVITE")

# What the UPF counted for each session, by the SMF's log.
smf_log = open(f"{OUT}/smf.log").read()
voice = [int(n) for n in re.findall(r"flow of PCC rule af-\S+ on smContextRef \S+ ended with (\d+) octets on rating group 2", smf_log)]
check("both phones' speech is counted on the call's flow, both ways", len(voice) == 2 and min(voice) > 0 and
      all(abs(v - 2 * 50 * 200 * float(SECONDS)) < 0.1 * v for v in voice), f"{voice} octets, {2 * 50 * 200} a second expected")

for _ in range(100):
    rows = ledger.records(SUPI_A, SUPI_B)
    if len({r[1] for r in rows if r[2] == "Release"}) >= 5:
        break
    time.sleep(0.2)
# One record per session and rating group says at the end what was used and what it cost.
released = [r for r in rows if r[2] == "Release"]
check("sessions ended", len({r[1] for r in released}) == 5, "2 data, 2 IMS, 1 call")
speech = {s: sum(r[5] for r in released if r[0] == s and r[4] == 2 and r[5] > 0) for s in (SUPI_A, SUPI_B)}
check("the records have the octets of the speech", sorted(speech.values()) == sorted(voice), list(speech.values()))
call = [r for r in released if r[4] == 12]
check("the caller pays the call, once", [r[0] for r in call] == [SUPI_A], [f"{r[6]:f} EUR" for r in call])
seconds = call[0][6] / PRICE[12] if call else Decimal(0)
check("the call's record has its length", abs(seconds - Decimal(SECONDS)) < 2, f"{seconds:.0f} s")

for name, supi in (("a", SUPI_A), ("b", SUPI_B)):
    # Each rating group has its own final record (ADR-0949); what is not speech is on the default one, the SIP signalling.
    octets = {2: speech[supi], 1: sum(r[5] for r in released if r[0] == supi and r[4] == 1 and r[5] > 0)}
    check(f"phone {name}: no money without a rating group", [r for r in released if r[0] == supi and r[4] is None and r[6] > 0], [])
    want = octets[1] * PRICE[1] + octets[2] * PRICE[2]  # ADR-0890: each at its own price
    want += (call[0][6] if call and name == "a" else 0)
    ledger.check_money(f"phone {name}", supi, Decimal(10), want)

finish()
