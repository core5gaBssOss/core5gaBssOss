#!/usr/bin/env python3
"""ADR-1023: does each program's login have the rights that its SQL needs in the `charging` database?

    scripts/db/check_rights.py <command that runs psql in that database as the administrator ...>
    scripts/db/check_rights.py docker exec <container> psql -U postgres -d charging

Reads the SQL out of the source text. A table whose name is put together at run time is not seen.
"""
import collections
import glob
import os
import re
import subprocess
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
PROGRAMS = {"nfs/chf": "chf", "bss/product-catalog": "product_catalog", "bss/subscriber-management": "subscriber_management",
            "bss/balance-management": "balance_management", "bss/roaming-interconnect": "roaming_interconnect",
            "bss/provisioning": "provisioning"}
RIGHTS = {"INSERT INTO": "INSERT", "UPDATE": "UPDATE", "DELETE FROM": "DELETE", "FROM": "SELECT", "JOIN": "SELECT"}


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    given = collections.defaultdict(set)
    tables = set()
    rows = subprocess.run(
        [*sys.argv[1:], "-tAc",
         "SELECT r.rolname, n.nspname || '.' || c.relname, p.name FROM pg_roles r, pg_class c JOIN pg_namespace n ON n.oid = "
         "c.relnamespace, (VALUES ('SELECT'), ('INSERT'), ('UPDATE'), ('DELETE'), ('')) AS p(name) WHERE c.relkind IN ('r', 'p') "
         "AND n.nspname NOT IN ('pg_catalog', 'information_schema') AND r.rolname IN (%s) AND (p.name = '' OR "
         "has_table_privilege(r.oid, c.oid, nullif(p.name, '')))" % ", ".join("'%s'" % p for p in PROGRAMS.values())],
        capture_output=True, text=True, check=True).stdout.split()
    for row in rows:
        login, table, right = row.split("|")
        tables.add(table)
        given[login, table].add(right)
    if not tables:
        sys.exit("no tables: is this the charging database, with its logins?")
    missing = 0
    for folder, login in PROGRAMS.items():
        text = ""
        for path in glob.glob(os.path.join(ROOT, folder, "src", "**", "*.[ch]pp"), recursive=True):
            with open(path, encoding="utf-8") as f:
                text += f.read()
        text = re.sub(r'"\s*"', "", text)  # a statement over several lines
        needed = set()
        for verb, table in re.findall(r"\b(INSERT INTO|UPDATE|DELETE FROM|FROM|JOIN)\s+([a-z_]+\.[a-z_]+)", text):
            if table in tables:
                needed.add((table, RIGHTS[verb]))
        # Both need UPDATE as well: INSERT ... ON CONFLICT DO UPDATE, and SELECT ... FOR UPDATE.
        for statement in re.findall(r'"([^"]*)"', text):
            table = re.search(r"INSERT INTO\s+([a-z_]+\.[a-z_]+)", statement)
            if table and "DO UPDATE" in statement:
                needed.add((table.group(1), "UPDATE"))
            table = re.search(r"\bFROM\s+([a-z_]+\.[a-z_]+)", statement)
            if table and "FOR UPDATE" in statement:
                needed.add((table.group(1), "UPDATE"))
        needed = {n for n in needed if n[0] in tables}
        for table, right in sorted(needed):
            if right not in given[login, table]:
                missing += 1
                print("%s may not %s on %s" % (login, right, table))
        print("%s: %d rights needed" % (login, len(needed)))
    # A column that counts by itself needs its sequence.
    rows = subprocess.run(
        [*sys.argv[1:], "-tAc",
         "SELECT DISTINCT r.rolname, s.oid::regclass FROM pg_class s JOIN pg_depend d ON d.objid = s.oid AND d.deptype IN ('a', 'i') "
         "AND d.refclassid = 'pg_class'::regclass, pg_roles r WHERE s.relkind = 'S' AND r.rolname IN (%s) AND "
         "has_table_privilege(r.oid, d.refobjid, 'INSERT') AND NOT has_sequence_privilege(r.oid, s.oid, 'USAGE')"
         % ", ".join("'%s'" % p for p in PROGRAMS.values())],
        capture_output=True, text=True, check=True).stdout.split()
    for row in rows:
        missing += 1
        print("%s may not use the sequence %s" % tuple(row.split("|")))
    sys.exit(1 if missing else 0)


if __name__ == "__main__":
    main()
