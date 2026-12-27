#!/usr/bin/env python3
"""figures.py <output directory of run.sh> <phones>: the figures of one run, from the phones' log, and whether it counts."""
import json
import os
import re
import statistics
import sys
from datetime import datetime

out, phones = sys.argv[1], int(sys.argv[2])
STEPS = {
    "registration": ("Sending Initial Registration", "Initial Registration is successful"),
    "session": ("Sending PDU Session Establishment Request", "PDU Session establishment is successful"),
}
LINE = re.compile(r"^\[(\S+ \S+)\] \[(?:(\d+)\|)?(nas|rrc)\] \[\w+\] (.*)")
starts, ends, sent, algorithms = ({s: {} for s in STEPS} for _ in range(2)), None, dict.fromkeys(STEPS, 0), set()
starts, ends = starts
asked = "apn: 'internet'" in open(out + "/ue.yaml").read()
waiting, lost = set(), set()  # phones whose radio connection is asked for, and those that never got it
for line in open(out + "/ue.log", errors="replace"):
    m = LINE.match(line)
    if not m:
        continue
    at, phone, text = datetime.strptime(m[1], "%Y-%m-%d %H:%M:%S.%f").timestamp(), m[2], m[4]
    if text.startswith("RRC connection established"):
        waiting.discard(phone)
    elif text.startswith("Sending Initial Registration"):
        if phone in waiting:
            lost.add(phone)
        waiting.add(phone)
    if text.startswith("Selected integrity"):
        algorithms.add(text)
    for step, (first, last) in STEPS.items():
        if text.startswith(first):
            sent[step] += 1
            starts[step].setdefault(phone, at)
        elif text.startswith(last):
            ends[step].setdefault(phone, at)

result, problems = {"phones": phones, "algorithms": sorted(algorithms)}, []
for step in STEPS:
    if step == "session" and not asked:
        continue
    took = sorted((ends[step][p] - starts[step][p]) * 1000 for p in ends[step])
    result[step] = {"done": len(took), "requests_sent": sent[step]}
    if len(took) != phones:
        problems.append(f"{step}: {len(took)} of {phones}")
    if len(took) > 1:
        result[step] |= {
            "all_ms": round((max(ends[step].values()) - min(starts[step].values())) * 1000),
            "median_ms": round(statistics.median(took)),
            "p95_ms": round(statistics.quantiles(took, n=20, method="inclusive")[18]),
        }
if result["algorithms"] != ["Selected integrity[2] ciphering[2]"]:
    problems.append("not 128-NIA2 and 128-NEA2")

result["lost_on_the_simulated_radio"] = len(lost)
if lost:
    problems.append("a phone's first message was lost between the simulated phone and the gNB")
began = starts["registration"].values()
result["phones_began_within_ms"] = round((max(began) - min(began)) * 1000) if began else None
if not began or max(began) - min(began) > 0.25:
    problems.append("the phones did not begin together")

UNIT = {"B": 1, "KiB": 2**10, "MiB": 2**20, "GiB": 2**30}
STORES = ("valkey", "postgres-udr", "postgres-chf", "doris", "db")
for when in ("rest", "after"):
    if not os.path.exists(f"{out}/memory-{when}.txt"):
        continue
    programs = stores = 0.0
    for line in open(f"{out}/memory-{when}.txt"):
        name, used = line.split()[:2]
        name = name.split("-", 1)[1]
        value, unit = re.match(r"([\d.]+)(\w+)", used).groups()
        size = float(value) * UNIT[unit] / 2**20
        if name in STORES:
            stores += size
        elif name not in ("ran", "dn", "webui"):
            programs += size
    result[f"memory_{when}_mib"] = {"programs": round(programs), "stores": round(stores)}

busy = float(open(out + "/busy-before.txt").read())
result["busy_before_percent"] = busy
if busy > 5:
    problems.append("the machine was not idle")
if os.path.exists(out + "/invalid.txt"):
    problems.append(open(out + "/invalid.txt").read().strip())
if any("running=false" in p or "restarts=0" not in p for p in open(out + "/programs.txt")):
    problems.append("a program stopped or was restarted")
result["valid"], result["problems"] = not problems, problems
json.dump(result, open(out + "/figures.json", "w"), indent=1)
print(json.dumps(result))
