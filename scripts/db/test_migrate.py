#!/usr/bin/env python3
"""Unit tests for scripts/db/migrate.py (ADR-0762), with an in-memory executor in place of psql."""
import json
import re
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import migrate  # noqa: E402


class FakeExecutor(migrate.Executor):
    def __init__(self, fail_on=None):
        self.rows = {}
        self.ran = []
        self.fail_on = fail_on
        self.tables = False
        self.products = []

    def record_product(self, version, state):
        self.products.append((version, state))

    def has_tables(self):
        return self.tables or bool(self.ran)

    def applied(self):
        return dict(self.rows)

    def apply(self, m):
        if m.version == self.fail_on:
            raise RuntimeError("syntax error at or near \"BROKEN\"")
        self.ran.append(m.version)
        self.rows[m.version] = (m.relpath, m.sha256)

    def record_baseline(self, m):
        self.rows[m.version] = (m.relpath, m.sha256)


class MigrateTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        (self.root / "base.sql").write_text("CREATE TABLE t (a int);\n")
        d = self.root / "more"
        d.mkdir()
        (d / "0002-add-b.sql").write_text("ALTER TABLE t ADD COLUMN b int;\n")
        (d / "0003-add-c.sql").write_text("ALTER TABLE t ADD COLUMN c int;\n")
        (d / "README.md").write_text("not a migration\n")
        self.manifest = self.root / "m.json"
        self.manifest.write_text(json.dumps({"stores": {"s": {
            "database": "s", "files": [{"version": "0001", "file": "base.sql"}], "dir": "more"}}}))
        self.ex = FakeExecutor()

    def tearDown(self):
        self.tmp.cleanup()

    def run_cli(self, *argv, ex=None):
        ex = ex or self.ex
        return migrate.main(list(argv), executor_factory=lambda n, s, u: ex,
                            manifest_path=self.manifest, root=self.root)

    def test_up_applies_every_pending_migration_in_order(self):
        self.assertEqual(self.run_cli("up"), 0)
        self.assertEqual(self.ex.ran, ["0001", "0002", "0003"])

    def test_up_twice_runs_nothing_the_second_time(self):
        self.run_cli("up")
        self.ex.ran.clear()
        self.assertEqual(self.run_cli("up"), 0)
        self.assertEqual(self.ex.ran, [])

    def test_up_to_stops_at_the_given_version(self):
        self.assertEqual(self.run_cli("up", "--to", "2"), 0)
        self.assertEqual(self.ex.ran, ["0001", "0002"])

    def test_a_failing_migration_stops_the_run_and_is_not_recorded(self):
        ex = FakeExecutor(fail_on="0002")
        self.assertEqual(self.run_cli("up", ex=ex), 1)
        self.assertEqual(ex.ran, ["0001"])
        self.assertNotIn("0002", ex.rows)

    def test_a_changed_applied_migration_is_refused(self):
        self.run_cli("up")
        (self.root / "more" / "0002-add-b.sql").write_text("ALTER TABLE t ADD COLUMN bb int;\n")
        self.ex.ran.clear()
        self.assertEqual(self.run_cli("up"), 2)
        self.assertEqual(self.ex.ran, [])
        self.assertEqual(self.run_cli("status"), 2)

    def test_a_new_migration_numbered_below_the_newest_applied_is_refused(self):
        self.run_cli("up", "--to", "1")
        self.run_cli("up")  # 0002, 0003
        (self.root / "more" / "0002-add-b.sql").rename(self.root / "more" / "0004-add-b.sql")
        self.ex.rows.pop("0002")
        (self.root / "more" / "0002-late.sql").write_text("SELECT 1;\n")
        self.assertEqual(self.run_cli("up"), 2)

    def test_baseline_records_without_running_then_up_runs_the_rest(self):
        self.assertEqual(self.run_cli("baseline", "--store", "s", "--to", "1"), 0)
        self.assertEqual(self.ex.ran, [])
        self.assertIn("0001", self.ex.rows)
        self.assertEqual(self.run_cli("up"), 0)
        self.assertEqual(self.ex.ran, ["0002", "0003"])

    def adoptable(self, through="0002"):
        m = json.loads(self.manifest.read_text())
        if through:
            m["stores"]["s"]["initdb_through"] = through
        self.manifest.write_text(json.dumps(m))

    def test_adopt_takes_over_a_database_made_by_initdb(self):
        self.adoptable()
        self.ex.tables = True
        self.assertEqual(self.run_cli("up", "--adopt"), 0)
        self.assertEqual(self.ex.ran, ["0003"])
        self.assertEqual(self.run_cli("up", "--adopt"), 0)
        self.assertEqual(self.ex.ran, ["0003"])

    def test_adopt_creates_an_empty_database(self):
        self.adoptable()
        self.assertEqual(self.run_cli("up", "--adopt"), 0)
        self.assertEqual(self.ex.ran, ["0001", "0002", "0003"])

    def test_adopt_runs_all_when_the_owner_made_the_tables(self):
        self.adoptable()
        m = json.loads(self.manifest.read_text())
        m["stores"]["s"]["initdb_through"] = None
        self.manifest.write_text(json.dumps(m))
        self.ex.tables = True
        self.assertEqual(self.run_cli("up", "--adopt"), 0)
        self.assertEqual(self.ex.ran, ["0001", "0002", "0003"])

    def test_adopt_refuses_when_the_manifest_does_not_say_what_is_there(self):
        self.ex.tables = True
        self.assertEqual(self.run_cli("up", "--adopt"), 2)
        self.assertEqual(self.ex.ran, [])

    def test_baseline_refuses_a_database_with_recorded_migrations(self):
        self.run_cli("up", "--to", "1")
        self.assertEqual(self.run_cli("baseline", "--store", "s", "--to", "2"), 2)

    def test_the_version_is_recorded_once_every_store_is_ready(self):
        stores = json.loads(self.manifest.read_text())["stores"]
        self.manifest.write_text(json.dumps({"stores": {"operator_iam": stores["s"], "z": stores["s"]}}))
        made = {"operator_iam": FakeExecutor(), "z": FakeExecutor(fail_on="0003")}
        product = self.root / "product.json"
        product.write_text('{"version": "1.2.3", "state": "released"}')

        def up(*more):
            return migrate.main(["up", *more], executor_factory=lambda n, s, u: made[n],
                                manifest_path=self.manifest, root=self.root, product_path=product)
        self.assertEqual(up(), 1)
        self.assertEqual(made["operator_iam"].products, [], "one store is not at this version")
        made["z"].fail_on = None
        self.assertEqual(up("--store", "operator_iam"), 0)
        self.assertEqual(made["operator_iam"].products, [])
        self.assertEqual(up(), 0)
        self.assertEqual(made["operator_iam"].products, [("1.2.3", "released")])
        product.write_text('{"version": "1.2\'; --", "state": "released"}')
        self.assertEqual(up(), 2)

    def test_the_shipped_version_agrees_with_the_build(self):
        version, state = migrate.load_product()
        built = re.search(r"^project\([^)]*?VERSION ([0-9.]+)",
                          (migrate.REPO / "CMakeLists.txt").read_text(), re.M).group(1)
        number = [tuple(map(int, v.split("."))) for v in (version, built)]
        if state == "released":
            self.assertEqual(version, built, "docs/RELEASING.md, step 1")
        else:
            self.assertGreater(*number, "the next version is the one in development")

    def test_an_unknown_store_is_a_usage_error(self):
        self.assertEqual(self.run_cli("status", "--store", "nope"), 2)

    def test_two_files_with_one_number_are_refused(self):
        (self.root / "more" / "0003-dup.sql").write_text("SELECT 1;\n")
        self.assertEqual(self.run_cli("status"), 2)

    def test_non_transactional_marks_only_the_named_version(self):
        data = json.loads(self.manifest.read_text())
        data["stores"]["s"]["non_transactional"] = ["3"]
        _, migrations = migrate.load_store(data, "s", self.root)
        self.assertEqual([m.transactional for m in migrations], [True, True, False])
        data["stores"]["s"]["non_transactional"] = ["9"]
        with self.assertRaises(migrate.UsageError):
            migrate.load_store(data, "s", self.root)

    def test_the_shipped_manifest_loads_every_store(self):
        manifest = json.loads(migrate.MANIFEST.read_text())
        for name in manifest["stores"]:
            _, migrations = migrate.load_store(manifest, name)
            self.assertTrue(migrations, name)
            versions = [m.version for m in migrations]
            self.assertEqual(versions, sorted(versions), name)

    def test_a_released_migration_never_changes(self):
        # ADR-1033: an installation refuses its upgrade when a migration that it has applied is another one now.
        manifest = json.loads(migrate.MANIFEST.read_text())
        shipped = {m.relpath: m for name in manifest["stores"] for m in migrate.load_store(manifest, name)[1]}
        lines = (migrate.REPO / "deploy/db/released-migrations.sha256").read_text().splitlines()
        released = dict(reversed(line.split("  ", 1)) for line in lines if not line.startswith("#"))
        self.assertTrue(released)
        for path, sha256 in released.items():
            self.assertIn(path, shipped, "a released migration is gone")
            self.assertEqual(shipped[path].sha256, sha256, f"{path} changed after its release: add a new migration instead")

    def test_a_new_migration_comes_after_the_released_ones(self):
        manifest = json.loads(migrate.MANIFEST.read_text())
        text = (migrate.REPO / "deploy/db/released-migrations.sha256").read_text()
        for name in manifest["stores"]:
            seen_new = None
            for m in migrate.load_store(manifest, name)[1]:
                if m.relpath in text:
                    self.assertIsNone(seen_new, f"{name}: {seen_new} is older than the released {m.relpath}")
                else:
                    seen_new = m.relpath


if __name__ == "__main__":
    unittest.main()
