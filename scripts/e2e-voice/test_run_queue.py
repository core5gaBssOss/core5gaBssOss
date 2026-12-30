#!/usr/bin/env python3
"""ADR-1020: the queue deletes only after every check passed and the evidence is saved."""
import contextlib
import io
import json
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import run_queue


def sh(name, script, **more):
    return {"name": name, "command": ["sh", "-c", script], "hours": 0.01, **more}


class RunQueue(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.folder = Path(self.tmp.name)
        self.addCleanup(self.tmp.cleanup)

    def play(self, runs, **more):
        file = self.folder / "queue.json"
        file.write_text(json.dumps({"folder": str(self.folder / "runs"), "min_free_gb": 0, "runs": runs, **more}))
        return run_queue.Queue(run_queue.load(file)).start()

    def run_of(self, name, check="true", evidence="echo right > result.txt"):
        return {"name": name, "steps": [sh("traffic", f"echo data > data; {evidence}"), sh("check", check)],
                "evidence": ["result.txt"], "clean": [sh("data", "rm {run}/data")]}

    def test_the_next_run_starts_after_the_first_is_cleaned(self):
        second = self.run_of("two")
        second["steps"].insert(0, sh("before", "test ! -e ../one/data"))
        self.assertEqual(self.play([self.run_of("one"), second]), 0)
        for name in ("one", "two"):
            self.assertFalse((self.folder / "runs" / name / "data").exists())
            self.assertEqual((self.folder / "runs/evidence" / name / "result.txt").read_text(), "right\n")

    def test_a_failed_check_keeps_the_data_and_stops_the_queue(self):
        self.assertEqual(self.play([self.run_of("one", check="exit 1"), self.run_of("two")]), 1)
        self.assertTrue((self.folder / "runs/one/data").exists())
        self.assertFalse((self.folder / "runs/two").exists())

    def test_a_number_above_the_limit_or_no_number_keeps_the_data(self):
        for name, output, code in (("none", "0", 0), ("some", "90", 0), ("wrong", "91", 1), ("nothing", "", 1),
                                   ("error", "ERROR 2002", 1), ("two", "0\n0", 1), ("negative", "-1", 1)):
            with self.subTest(name):
                run = self.run_of(name, check=f"printf '{output}'")
                run["steps"][1]["at_most"] = 90
                self.assertEqual(self.play([run]), code)
                self.assertEqual((self.folder / "runs" / name / "data").exists(), bool(code))

    def test_missing_or_empty_evidence_keeps_the_data(self):
        for name, evidence in (("none", "true"), ("empty", ": > result.txt")):
            with self.subTest(name):
                self.assertEqual(self.play([self.run_of(name, evidence=evidence)]), 1)
                self.assertTrue((self.folder / "runs" / name / "data").exists())

    def test_it_goes_on_where_it_stopped(self):
        run = self.run_of("one", check="test -e ../../repaired")
        run["steps"][0] = sh("traffic", "echo x >> times; echo data > data; echo right > result.txt")
        self.assertEqual(self.play([run]), 1)
        (self.folder / "repaired").touch()
        run["steps"][1]["repeat"] = True
        self.assertEqual(self.play([run]), 0)
        self.assertEqual((self.folder / "runs/one/times").read_text(), "x\n")

    def test_a_step_that_was_interrupted_is_not_started_twice(self):
        run = self.run_of("one")
        state = {"one": {"done": [], "running": "step:traffic", "state": "running"}}
        (self.folder / "runs/one").mkdir(parents=True)
        (self.folder / "runs/queue-state.json").write_text(json.dumps(state))
        self.assertEqual(self.play([run]), 1)
        self.assertFalse((self.folder / "runs/one/data").exists())

    def test_a_step_that_takes_too_long_stops_the_queue(self):
        run = self.run_of("one")
        run["steps"][1] = {"name": "check", "command": ["sleep", "30"], "hours": 0.0001}
        self.assertEqual(self.play([run]), 1)
        self.assertTrue((self.folder / "runs/one/data").exists())

    def test_a_full_disk_starts_nothing(self):
        self.assertEqual(self.play([self.run_of("one")], min_free_gb=10**9), 1)
        self.assertFalse((self.folder / "runs/one").exists())

    def test_check_shows_the_real_paths_and_runs_nothing(self):
        file, out = self.folder / "queue.json", io.StringIO()
        file.write_text(json.dumps({"folder": str(self.folder / "runs"), "min_free_gb": 7, "runs": [self.run_of("one")]}))
        with mock.patch("sys.argv", ["run_queue.py", "check", str(file)]), contextlib.redirect_stdout(out):
            self.assertEqual(run_queue.main(), 0)
        self.assertIn(f"rm {self.folder}/runs/one/data", out.getvalue())
        self.assertIn("7 GB", out.getvalue())
        self.assertFalse((self.folder / "runs").exists())

    def test_names_that_leave_the_folder_are_refused(self):
        for name in ("../one", "..", "a/b"):
            with self.subTest(name), self.assertRaises(SystemExit):
                self.play([self.run_of(name)])


if __name__ == "__main__":
    unittest.main()
