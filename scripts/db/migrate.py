#!/usr/bin/env python3
"""Versioned schema migrations for the project's PostgreSQL stores (ADR-0762, v0.4.0 track B11).

The manifest deploy/db/migrations.json lists each store's migrations in order. Every applied
migration is recorded in the store's own table public.schema_migrations (version, file name, SHA-256
of the file, time). A migration runs in one transaction together with its record, so a failed file
leaves no trace. Commands:

  status   [--store S]             applied, pending, and applied-but-changed migrations
  up       [--store S] [--to V]    apply pending migrations in order (stops at V)
  up --adopt                       the same, but a database with tables and no records is first
                                   baselined up to the store's `initdb_through` (ADR-0874)
                                   An `up` of every store also records the version of the product
                                   (deploy/db/product.json) for the operator screens (ADR-1075)
  baseline --store S --to V        record 1..V as applied WITHOUT running them, for a database that
                                   was created from the same files before this tool existed
                                   (compose initdb, init-domain-dbs.sh)

The connection URL of a store comes from --url, else its url_env variable (e.g. MIGRATE_URL_UDR),
else libpq's own PG* environment with the store's database name. SQL runs through `psql`, so the
tool needs no Python database driver. Exit codes: 0 ok, 1 a migration failed, 2 a usage or
consistency error (unknown store, an applied migration's file changed or vanished, an unrecorded
gap).
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Optional, Sequence

REPO = Path(__file__).resolve().parents[2]
MANIFEST = REPO / "deploy" / "db" / "migrations.json"
PRODUCT = REPO / "deploy" / "db" / "product.json"  # ADR-1075
PRODUCT_STORE = "operator_iam"
TRACKING_DDL = (
    "CREATE TABLE IF NOT EXISTS public.schema_migrations ("
    " version TEXT PRIMARY KEY,"
    " file TEXT NOT NULL,"
    " sha256 TEXT NOT NULL,"
    " applied_at TIMESTAMPTZ NOT NULL DEFAULT now(),"
    " baselined BOOLEAN NOT NULL DEFAULT false)"
)
NUMBERED = re.compile(r"^(\d{2,4})-[A-Za-z0-9._-]+\.sql$")


@dataclass(frozen=True)
class Migration:
    version: str  # zero-padded to 4 digits, so string order is numeric order
    path: Path
    transactional: bool = True  # False: the file manages transactions itself (e.g. CALL ... COMMIT)

    @property
    def sha256(self) -> str:
        return hashlib.sha256(self.path.read_bytes()).hexdigest()

    @property
    def relpath(self) -> str:
        try:
            return str(self.path.relative_to(REPO))
        except ValueError:
            return str(self.path)


class UsageError(Exception):
    pass


def load_product(path: Path = PRODUCT) -> tuple[str, str]:
    product = json.loads(path.read_text())
    version, state = product.get("version", ""), product.get("state", "")
    if not re.fullmatch(r"\d+\.\d+\.\d+", version) or state not in ("released", "in development"):
        raise UsageError(f"{path.name}: expected a version X.Y.Z that is released or in development")
    return version, state


def load_store(manifest: dict, name: str, root: Path = REPO) -> tuple[dict, list[Migration]]:
    stores = manifest.get("stores", {})
    if name not in stores:
        raise UsageError(f"unknown store '{name}' (known: {', '.join(sorted(stores))})")
    spec = stores[name]
    found: dict[str, Path] = {}
    for entry in spec.get("files", []):
        version = f"{int(entry['version']):04d}"
        found[version] = root / entry["file"]
    if "dir" in spec and (root / spec["dir"]).is_dir():
        for p in sorted((root / spec["dir"]).iterdir()):
            m = NUMBERED.match(p.name)
            if not m:
                continue
            version = f"{int(m.group(1)):04d}"
            if version in found:
                raise UsageError(f"{name}: two migrations numbered {version}: {found[version]} and {p}")
            found[version] = p
    for version, path in found.items():
        if not path.is_file():
            raise UsageError(f"{name}: migration {version} file missing: {path}")
    outside = {f"{int(v):04d}" for v in spec.get("non_transactional", [])}
    unknown = outside - set(found)
    if unknown:
        raise UsageError(f"{name}: non_transactional names unknown version(s) {sorted(unknown)}")
    return spec, [Migration(v, found[v], v not in outside) for v in sorted(found)]


# --- the database side, behind an interface so the tests can replace it ----------------------------

class Executor:
    """Runs SQL against one store. The real one shells out to psql."""

    def applied(self) -> dict[str, tuple[str, str]]:  # version -> (file, sha256)
        raise NotImplementedError

    def has_tables(self) -> bool:  # any table besides schema_migrations
        raise NotImplementedError

    def apply(self, migration: Migration) -> None:
        raise NotImplementedError

    def record_baseline(self, migration: Migration) -> None:
        raise NotImplementedError

    def record_product(self, version: str, state: str) -> None:  # only when it is not the newest
        raise NotImplementedError


class PsqlExecutor(Executor):
    def __init__(self, url: Optional[str], database: str, psql: str = "psql") -> None:
        self.base = [psql, "-X", "-q", "-v", "ON_ERROR_STOP=1"]
        self.base += [url] if url else ["-d", database]

    def _run(self, args: Sequence[str]) -> str:
        proc = subprocess.run([*self.base, *args], capture_output=True, text=True)
        if proc.returncode != 0:
            raise RuntimeError(proc.stderr.strip() or f"psql exited {proc.returncode}")
        return proc.stdout

    @staticmethod
    def _record_sql(m: Migration, baselined: bool) -> str:
        file = m.relpath.replace("'", "''")
        flag = "true" if baselined else "false"
        return (f"INSERT INTO public.schema_migrations (version, file, sha256, baselined) "
                f"VALUES ('{m.version}', '{file}', '{m.sha256}', {flag})")

    def applied(self) -> dict[str, tuple[str, str]]:
        self._run(["-c", TRACKING_DDL])
        out = self._run(["-At", "-F", "\t", "-c",
                         "SELECT version, file, sha256 FROM public.schema_migrations ORDER BY version"])
        rows = {}
        for line in out.splitlines():
            if line.strip():
                version, file, sha = line.split("\t")
                rows[version] = (file, sha)
        return rows

    def has_tables(self) -> bool:
        return self._run(["-At", "-c",
                          "SELECT EXISTS (SELECT 1 FROM pg_tables WHERE schemaname NOT IN "
                          "('pg_catalog', 'information_schema', 'partman') "
                          "AND tablename <> 'schema_migrations')"]).strip() == "t"

    def apply(self, m: Migration) -> None:
        if m.transactional:
            # One transaction for the file and its record (--single-transaction wraps every -f/-c).
            self._run(["--single-transaction", "-f", str(m.path), "-c", self._record_sql(m, False)])
        else:
            # The file commits by itself; it is recorded only once it ran to the end. A failure
            # part-way can leave part of it applied (disclosed in ADR-0762).
            self._run(["-f", str(m.path)])
            self._run(["-c", self._record_sql(m, False)])

    def record_baseline(self, m: Migration) -> None:
        self._run(["-c", self._record_sql(m, True)])

    def record_product(self, version: str, state: str) -> None:
        self._run(["-c",
                   f"INSERT INTO iam.product_version (version, state) SELECT '{version}', '{state}' "
                   f"WHERE NOT EXISTS (SELECT 1 FROM (SELECT version, state FROM iam.product_version "
                   f"ORDER BY id DESC LIMIT 1) newest "
                   f"WHERE version = '{version}' AND state = '{state}')"])


# --- commands ------------------------------------------------------------------------------------

def classify(migrations: list[Migration], applied: dict[str, tuple[str, str]]):
    pending, changed, ok = [], [], []
    known = {m.version for m in migrations}
    for m in migrations:
        if m.version not in applied:
            pending.append(m)
        elif applied[m.version][1] != m.sha256:
            changed.append(m)
        else:
            ok.append(m)
    vanished = sorted(v for v in applied if v not in known)
    return ok, pending, changed, vanished


def check_consistent(name: str, migrations, applied) -> list[Migration]:
    ok, pending, changed, vanished = classify(migrations, applied)
    problems = [f"{name}: migration {m.version} ({m.relpath}) changed after it was applied"
                for m in changed]
    problems += [f"{name}: migration {v} is recorded as applied but no longer in the manifest"
                 for v in vanished]
    if applied and pending:
        newest = max(applied)
        gaps = [m for m in pending if m.version < newest]
        problems += [f"{name}: migration {m.version} is older than the newest applied ({newest}) "
                     f"but was never applied" for m in gaps]
    if problems:
        raise UsageError("\n".join(problems))
    return pending


def cmd_status(name, migrations, ex: Executor, out=print) -> int:
    ok, pending, changed, vanished = classify(migrations, ex.applied())
    for m in migrations:
        state = "applied" if m in ok else "CHANGED" if m in changed else "pending"
        out(f"{name} {m.version} {state:8} {m.relpath}")
    for v in vanished:
        out(f"{name} {v} VANISHED (recorded, not in the manifest)")
    return 2 if changed or vanished else 0


def cmd_up(name, migrations, ex: Executor, to: Optional[str], out=print) -> int:
    pending = check_consistent(name, migrations, ex.applied())
    limit = f"{int(to):04d}" if to else None
    for m in pending:
        if limit and m.version > limit:
            break
        out(f"{name}: applying {m.version} {m.relpath}")
        try:
            ex.apply(m)
        except RuntimeError as err:
            kept = "nothing of it was kept" if m.transactional else \
                "it runs without a transaction, so part of it may have been applied"
            out(f"{name}: migration {m.version} FAILED, {kept}: {err}")
            return 1
    out(f"{name}: up to date" if not pending else f"{name}: done")
    return 0


def cmd_baseline(name, migrations, ex: Executor, to: str, out=print) -> int:
    applied = ex.applied()
    if applied:
        raise UsageError(f"{name}: already has {len(applied)} recorded migration(s); baseline only "
                         f"applies to a database that has none")
    limit = f"{int(to):04d}"
    chosen = [m for m in migrations if m.version <= limit]
    if not chosen:
        raise UsageError(f"{name}: no migration at or below {limit}")
    for m in chosen:
        ex.record_baseline(m)
        out(f"{name}: baselined {m.version} {m.relpath} (not run)")
    return 0


def main(argv: Optional[Sequence[str]] = None,
         executor_factory: Optional[Callable[[str, dict, Optional[str]], Executor]] = None,
         manifest_path: Path = MANIFEST, root: Path = REPO, product_path: Path = PRODUCT) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=["status", "up", "baseline"])
    ap.add_argument("--store", help="one store from the manifest (default: every store; required for baseline)")
    ap.add_argument("--to", help="highest version to apply or baseline")
    ap.add_argument("--adopt", action="store_true",
                    help="up: baseline a database that was made without this tool first")
    ap.add_argument("--url", help="connection URL (only with --store)")
    args = ap.parse_args(argv)
    manifest = json.loads(Path(manifest_path).read_text())
    names = [args.store] if args.store else sorted(manifest.get("stores", {}))
    try:
        if args.command == "baseline" and (not args.store or not args.to):
            raise UsageError("baseline needs --store and --to")
        if args.adopt and args.command != "up":
            raise UsageError("--adopt goes with up")
        if args.url and not args.store:
            raise UsageError("--url needs --store")
        rc = 0
        product = None
        for name in names:
            spec, migrations = load_store(manifest, name, root)
            if executor_factory:
                ex = executor_factory(name, spec, args.url)
            else:
                url = args.url or os.environ.get(spec.get("url_env", ""), "") or None
                ex = PsqlExecutor(url, spec["database"])
            if args.command == "status":
                rc = max(rc, cmd_status(name, migrations, ex))
            elif args.command == "up":
                if args.adopt and not ex.applied() and ex.has_tables():
                    if "initdb_through" not in spec:
                        raise UsageError(f"{name}: has tables but no records, and the manifest does "
                                         f"not say which migrations they are (initdb_through)")
                    if spec["initdb_through"] is not None:
                        cmd_baseline(name, migrations, ex, spec["initdb_through"])
                rc = max(rc, cmd_up(name, migrations, ex, args.to))
                if rc == 1:
                    return 1
                if name == PRODUCT_STORE and rc == 0 and not args.store and not args.to:
                    product = ex
            else:
                rc = max(rc, cmd_baseline(name, migrations, ex, args.to))
        if product and rc == 0:  # every store is at this version
            version, state = load_product(product_path)
            product.record_product(version, state)
            print(f"product: version {version}, {state}")
        return rc
    except UsageError as err:
        print(f"migrate: {err}", file=sys.stderr)
        return 2
    except RuntimeError as err:
        print(f"migrate: {err}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
