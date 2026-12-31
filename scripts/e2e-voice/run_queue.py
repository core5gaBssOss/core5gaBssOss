#!/usr/bin/env python3
"""ADR-1020: runs one load run after the other without a person: run, check, save, clean, next.

    run_queue.py start queue.json     goes on where it stopped; the same command after a reboot
    run_queue.py status queue.json    one line for each run
    run_queue.py check queue.json     reads the file and says what would be done, and runs nothing

queue.json:
    {"folder": "/data/runs", "min_free_gb": 150, "report": ["notify-send", "{text}"],
     "runs": [{"name": "v0.5.0-2m",
               "steps":    [{"name": "traffic", "command": ["..."], "hours": 12}],
               "evidence": ["result.txt", "cdr-counts.tsv"],
               "clean":    [{"name": "cdrs", "command": ["..."], "hours": 1}]}]}

{run} in a command is the folder of the run and {name} its name. A step passes when its command ends with 0,
so each check is a step: a wrong charge must end with an error. With "at_most": 0 its output must also be one
number, and not a higher one: nothing, a text or a second line fails.
The data of a run is deleted only when all its steps passed and every file of `evidence` is there, not empty and
copied with its SHA-256. If not, the queue stops and deletes nothing.
A step that was running when the machine stopped is started again only with "repeat": true.
"""
import argparse
import fcntl
import hashlib
import json
import os
import re
import shlex
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path


class Stopped(Exception):
    """The queue stops here and keeps all data."""


def load(path):
    queue = json.loads(Path(path).read_text())
    names = [run["name"] for run in queue["runs"]]
    if len(set(names)) != len(names) or not all(re.fullmatch(r"[\w.-]+", n) and n.strip(".") for n in names):
        raise SystemExit("run_queue: each run needs a name of its own: letters, digits, '-', '_' and '.'")
    for run in queue["runs"]:
        if not run["steps"] or not run["evidence"]:
            raise SystemExit(f"run_queue: {run['name']}: steps and evidence must not be empty")
        for step in run["steps"] + run.get("clean", []):
            if not isinstance(step["command"], list) or not step["command"] or step["hours"] <= 0:
                raise SystemExit(f"run_queue: {run['name']}: {step['name']}: a command as a list, and hours above 0")
    return queue


class Queue:
    def __init__(self, queue):
        self.queue = queue
        self.folder = Path(queue["folder"])
        self.state_file = self.folder / "queue-state.json"
        self.state = json.loads(self.state_file.read_text()) if self.state_file.exists() else {}

    def save(self):
        new = self.state_file.with_suffix(".new")
        with new.open("w") as out:
            json.dump(self.state, out, indent=1)
            out.flush()
            os.fsync(out.fileno())
        new.replace(self.state_file)

    def of(self, run):
        return self.state.setdefault(run["name"], {"done": [], "running": None, "state": "waiting"})

    def tell(self, text):
        line = f"{time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())} {text}"
        print(line, flush=True)
        with (self.folder / "queue.log").open("a") as log:
            log.write(line + "\n")
        if self.queue.get("report"):
            command = [part.replace("{text}", text) for part in self.queue["report"]]
            try:
                subprocess.run(command, timeout=60, check=False)
            except (OSError, subprocess.TimeoutExpired) as error:
                print(f"report: {error}", flush=True)

    def command(self, run, step):
        folder = str(self.folder / run["name"])
        return [p.replace("{run}", folder).replace("{name}", run["name"]) for p in step["command"]]

    def step(self, run, step, kind):
        state, key = self.of(run), f"{kind}:{step['name']}"
        if key in state["done"]:
            return
        if state["running"] == key and not step.get("repeat"):
            raise Stopped(f"{key} was running when the queue ended")
        state["running"] = key
        self.save()
        folder = self.folder / run["name"]
        command = self.command(run, step)
        with (folder / f"{kind}-{step['name']}.log").open("ab") as log:
            before = log.tell()
            child = subprocess.Popen(command, cwd=folder, stdin=subprocess.DEVNULL, stdout=log, stderr=log,
                                     start_new_session=True)
            try:
                code = child.wait(step["hours"] * 3600)
            except subprocess.TimeoutExpired:
                os.killpg(child.pid, signal.SIGTERM)
                try:
                    child.wait(60)
                except subprocess.TimeoutExpired:
                    os.killpg(child.pid, signal.SIGKILL)
                    child.wait()
                raise Stopped(f"{key} took longer than {step['hours']} hours") from None
        if code != 0:
            raise Stopped(f"{key} ended with {code}")
        if "at_most" in step:
            output = (folder / f"{kind}-{step['name']}.log").read_bytes()[before:].decode(errors="replace").strip()
            if not re.fullmatch(r"\d+(\.\d+)?", output) or float(output) > step["at_most"]:
                raise Stopped(f"{key} gave {output[:100]!r}, at most {step['at_most']} is right")
        state["done"].append(key)
        state["running"] = None
        self.save()

    def keep(self, run):
        source, target = self.folder / run["name"], self.folder / "evidence" / run["name"]
        target.mkdir(parents=True, exist_ok=True)
        sums = []
        for name in run["evidence"]:
            file = source / name
            if not file.is_file() or file.stat().st_size == 0:
                raise Stopped(f"evidence {name} is missing or empty")
            copy = target / name
            copy.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(file, copy)
            digest = [hashlib.sha256(f.read_bytes()).hexdigest() for f in (file, copy)]
            if digest[0] != digest[1]:
                raise Stopped(f"evidence {name} was not copied correctly")
            sums.append(f"{digest[0]}  {name}\n")
        (target / "SHA256SUMS").write_text("".join(sums))

    def one(self, run):
        state = self.of(run)
        if state["state"] == "finished":
            return
        folder = self.folder / run["name"]
        if state["state"] == "waiting":
            free = shutil.disk_usage(self.folder).free / 1e9
            if free < self.queue["min_free_gb"]:
                raise Stopped(f"{free:.0f} GB free, {self.queue['min_free_gb']} needed")
            folder.mkdir(exist_ok=True)
            state["state"] = "running"
            self.save()
            self.tell(f"{run['name']}: started")
        if state["state"] == "running":
            for step in run["steps"]:
                self.step(run, step, "step")
            self.keep(run)
            state["state"] = "passed"
            self.save()
            self.tell(f"{run['name']}: passed, evidence saved")
        for step in run.get("clean", []):
            self.step(run, step, "clean")
        state["state"] = "finished"
        self.save()
        self.tell(f"{run['name']}: cleaned")

    def start(self):
        self.folder.mkdir(parents=True, exist_ok=True)
        with (self.folder / "queue.lock").open("w") as lock:
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                raise SystemExit("run_queue: this queue runs already") from None
            for run in self.queue["runs"]:
                try:
                    self.one(run)
                except (Stopped, OSError) as error:
                    passed = self.state.get(run["name"], {}).get("state") == "passed"
                    what = "passed, but STOPPED in the cleaning" if passed else "STOPPED, all data kept"
                    self.tell(f"{run['name']}: {what}: {error}")
                    return 1
            self.tell("queue: all runs finished")
            return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("action", choices=["start", "status", "check"])
    parser.add_argument("queue")
    args = parser.parse_args()
    queue = Queue(load(args.queue))
    if args.action == "start":
        return queue.start()
    if args.action == "check":
        print(f"free space needed: {queue.queue['min_free_gb']} GB; report: {shlex.join(queue.queue.get('report') or ['none'])}")
    for run in queue.queue["runs"]:
        state = queue.state.get(run["name"], {"state": "waiting", "running": None})
        print(run["name"], state["state"], state["running"] or "")
        if args.action == "check":
            for kind in ("steps", "clean"):
                for step in run.get(kind, []):
                    print(f"  {kind}: {step['name']}, at most {step['hours']} h: {shlex.join(queue.command(run, step))}")
                    if step.get("repeat"):
                        print("    can be started again")
                    if "at_most" in step:
                        print(f"    its number: at most {step['at_most']}")
            print(f"  evidence: {', '.join(run['evidence'])}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
