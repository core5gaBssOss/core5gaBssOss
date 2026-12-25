#!/usr/bin/env python3
"""traffic_figures.py <output directory of traffic.sh>: speed, loss and CPU time of each flow, from iperf3's own reports."""
import glob
import json
import sys

out, result = sys.argv[1], {}
for name in ("tcp-down", "tcp-up", "udp-down", "udp-up"):
    received = lost = packets = seconds = 0
    problems = []
    for path in glob.glob(f"{out}/{name}-*.json"):
        try:
            report = json.load(open(path))
        except json.JSONDecodeError:
            report = {"error": "no report"}
        if "error" in report:
            problems.append(report["error"])
            continue
        end = report["end"]
        got = end["sum_received"]  # what arrived, also for UDP
        received += got["bytes"]
        seconds = max(seconds, got["seconds"])
        if name.startswith("udp"):
            lost += got["lost_packets"]
            packets += got["packets"]
    (upf0, all0), (upf1, all1) = (map(float, line.split()) for line in open(f"{out}/{name}.cpu"))
    result[name] = {
        "mbit_s": round(received * 8 / seconds / 1e6, 1) if seconds else 0,
        "user_plane_cpu_s_per_gb": round((upf1 - upf0) / 1e6 / (received / 1e9), 2) if received else None,
        "machine_cpu_s_per_gb": round((all1 - all0) / 1e6 / (received / 1e9), 2) if received else None,
    }
    if packets:
        result[name]["loss_percent"] = round(100 * lost / packets, 3)
    if problems:
        result[name]["problems"] = problems
json.dump(result, open(out + "/traffic.json", "w"), indent=1)
print(json.dumps(result))
