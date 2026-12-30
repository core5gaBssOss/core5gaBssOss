#!/usr/bin/env python3
"""ADR-1021: a Dockerfile with every system package that the images of the network functions have at run time.

An image takes long to build, but only its base, its packages and one program are in it. So the image scan of CI builds
this one file and finds the same package faults as in all of them. It also fails when an image runs as root.
"""
import re
import sys
from pathlib import Path

ROOT_IS_NEEDED = {"upf": "loads kernel programs, sets routes and NAT", "postgres-chf": "its base changes the user itself"}

# The base image is older than its latest fixes, and has a service manager in Go that nothing here uses.
CLEAN_BASE = "apt-get update && apt-get upgrade -y && rm -f /usr/bin/pebble"


def main():
    packages, bases, faults = set(), set(), []
    for file in sorted(Path("deploy/docker").glob("*.Dockerfile")):
        name = file.name.removesuffix(".Dockerfile")
        text = file.read_text()
        last = text[[m.start() for m in re.finditer(r"^FROM ", text, re.M)][-1]:]
        users = re.findall(r"^USER (\S+)", last, re.M)
        if name not in ROOT_IS_NEEDED and (not users or users[-1].split(":")[0] in ("root", "0")):
            faults.append(f"{file}: runs as root")
        if name == "postgres-chf":
            continue
        bases.add(last.split()[1])
        if CLEAN_BASE not in last:
            faults.append(f"{file}: lacks '{CLEAN_BASE}' in its last stage")
        for part in re.findall(r"apt-get install -y --no-install-recommends(.*?)&&", last, re.S):
            packages |= set(part.replace("\\", " ").split())
    if len(bases) != 1:
        faults.append(f"more than one base image: {sorted(bases)}")
    if faults:
        sys.exit("\n".join(faults))
    print(f"FROM {bases.pop()}\nRUN {CLEAN_BASE} && apt-get install -y --no-install-recommends {' '.join(sorted(packages))}")


if __name__ == "__main__":
    main()
