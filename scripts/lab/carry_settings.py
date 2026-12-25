#!/usr/bin/env python3
"""The settings of this version for a machine that ran an older one.

  python3 scripts/lab/carry_settings.py --old v0.3.3 --machine <its settings folder> --out <new folder>

Takes config/*.json of this source tree and carries over each value that the machine had changed
from the old version's own file. Prints what it carried over, and what a person has to look at: a
changed setting that this version does not have, or whose default changed too. Values are not
printed, because some are secrets. Exit code 3: there is something to look at.
"""
import argparse
import json
import os
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
NONE = object()


def carry(old, machine, new, path=""):
    """Returns the merged value, the paths carried over, and the notes."""
    if machine == old or machine == new:
        return new, [], []
    if isinstance(machine, dict) and isinstance(new, dict) and (old is NONE or isinstance(old, dict)):
        out, carried, notes = dict(new), [], []
        before = {} if old is NONE else old
        for key in {**before, **machine}:
            where = f"{path}.{key}" if path else key
            if key not in machine:
                if key in new:
                    notes.append(f"{where}: the machine had taken it out; this version's value is used")
                continue
            if key not in new:
                if key not in before:
                    out[key] = machine[key]
                    carried.append(where)
                elif machine[key] != before[key]:
                    notes.append(f"{where}: changed on the machine, but this version does not have it")
                continue
            out[key], more, said = carry(before.get(key, NONE), machine[key], new[key], where)
            carried += more
            notes += said
        return out, carried, notes
    notes = [] if old is NONE or new == old else [f"{path}: changed on the machine and in this version; the machine's is used"]
    return machine, [path], notes


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--old", required=True, help="tag or commit the machine's settings were made for")
    ap.add_argument("--machine", required=True, type=pathlib.Path)
    ap.add_argument("--out", required=True, type=pathlib.Path)
    args = ap.parse_args()
    if args.out.resolve() in (args.machine.resolve(), ROOT / "config"):
        ap.error("--out has settings already; choose another folder")
    args.out.mkdir(parents=True, exist_ok=True)
    noted = False
    for file in sorted((ROOT / "config").glob("*.json")):
        shown = subprocess.run(["git", "-C", str(ROOT), "show", f"{args.old}:config/{file.name}"],
                               capture_output=True, text=True)
        old = json.loads(shown.stdout) if shown.returncode == 0 else NONE
        own = args.machine / file.name
        new = json.loads(file.read_text())
        merged, carried, notes = carry(old, json.loads(own.read_text()), new) if own.exists() else (new, [], [])
        with open(os.open(args.out / file.name, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "w") as f:
            json.dump(merged, f, indent=2)
        print(f"{file.name}: " + (", ".join(carried) if carried else "as in this version"))
        for note in notes:
            noted = True
            print(f"  LOOK: {note}")
    for own in sorted(args.machine.glob("*.json")):
        if not (ROOT / "config" / own.name).exists():
            noted = True
            print(f"{own.name}\n  LOOK: this version has no such file")
    return 3 if noted else 0


if __name__ == "__main__":
    sys.exit(main())
