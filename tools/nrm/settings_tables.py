#!/usr/bin/env python3
"""The settings of a function as normalized tables, and how its document is taken apart and put together (ADR-1053).

  settings_tables.py check postgresql://... amf smf ...   the shipped settings go through real tables and come back the same
  settings_tables.py write [--check]                      the migrations and the mapping that node-config is built with

A table has: name, parent, many (a row for each entry), and members: document key -> what holds it
  {"column": c}      a value; "secret": what the console's schemas call a credential, sealed by node-config
  {"group": {...}, "set": c}   an object in columns of the same row; c says that it is there
  {"text": h, "other": h}   what is either a text or an object
  {"table": t}       an object, a list or a map in rows of another table; `set` says that it is there when it is empty
"""
import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from config_model import INLINE, console_schemas, kind, resolve, snake  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
OWN_FILE = {"node-config"}  # it cannot ask itself
# One file, so one transaction, for each function: all the tables together need more locks than a
# PostgreSQL with its default settings has.
MIGRATIONS = ROOT / "deploy/db/migrations/settings"
MAPPING = ROOT / "bss/node-config/src/tables.json"
HEAD = """-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
"""
COMMON = HEAD + """CREATE SCHEMA common;
CREATE TABLE common.node (
    node text PRIMARY KEY,
    component text NOT NULL,
    version bigint NOT NULL,
    changed_by text NOT NULL,
    changed_at_ms bigint NOT NULL,
    delivered_sha256 text NOT NULL -- of the sealed document in etcd that these rows are
);
-- The settings that an operator changed. Their values are in the tables of the function.
CREATE TABLE common.operator_change (
    node text NOT NULL REFERENCES common.node(node) ON DELETE CASCADE,
    path text NOT NULL, -- a JSON pointer
    PRIMARY KEY (node, path)
);
CREATE TABLE common.history (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL,
    version bigint NOT NULL,
    at timestamptz NOT NULL DEFAULT now(),
    changed_by text NOT NULL,
    reason text NOT NULL CHECK (reason IN ('operator', 'program')) -- program: a release brought other settings
);
CREATE INDEX history_node ON common.history (node, id);
CREATE TABLE common.history_change (
    history_id bigint NOT NULL REFERENCES common.history(id) ON DELETE CASCADE,
    path text NOT NULL,
    old_value text, -- JSON; NULL: the setting was not there. Sealed when it is a secret
    new_value text,
    PRIMARY KEY (history_id, path)
);
"""


class Tables:
    def __init__(self, function, schema):
        self.function, self.tables, self.open = function, {}, []
        root = self.table("setting", None, None)
        root["columns"].append(("node", "text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE"))
        # How a node finds node-config and logs in to Valkey: in the file of an installation, not in the
        # shipped one, so the console's schemas do not have them.
        keys = ["node_config_base_url", "node_config_certs_dir"]
        keys += ["redis_user", "redis_password_file"] if "redis_url" in schema["properties"] else []
        reach = {k: {"type": "string"} for k in keys}
        self.members(root, root["members"], reach | schema["properties"], "", set(schema.get("required") or []))

    def table(self, wanted, parent, how):
        name, n = wanted[:58].strip("_"), 2
        if name in self.tables and parent:
            wanted = name = f"{parent['name']}_{wanted}"[-58:].strip("_")
        while name in self.tables:
            name, n = f"{wanted[-55:].strip('_')}_{n}", n + 1
        out = self.tables[name] = {"name": name, "parent": parent and parent["name"], "how": how, "columns": [], "members": {}}
        return out

    @staticmethod
    def column(table, name, sql):
        taken = {c[0] for c in table["columns"]} | {"id", "parent_id", "position", "key"}
        while name in taken:
            name += "_"
        table["columns"].append((name, sql))
        return name

    def members(self, table, into, properties, prefix, required):
        for key, schema in properties.items():
            into[key] = self.holder(table, schema, prefix + snake(key), key in required, key)

    def holder(self, table, schema, name, required, key):
        s, f, _ = resolve(schema, "")
        forms = s.get("oneOf") or []
        if "string" in (types := [one.get("type") for one in forms]) and "object" in types:
            text, other = (self.holder(table, forms[types.index(t)], name + suffix, False, key)
                           for t, suffix in (("string", ""), ("object", "_object")))
            return {"text": text, "other": other}
        k = kind(s, f)
        needed = " NOT NULL" if required else ""
        if k[0] == "value":
            allowed = ""
            if k[2]:
                q = [("'" + str(v).replace("'", "''") + "'") if k[1] == "text" else str(v) for v in k[2]]
                allowed = f" CHECK (%s IN ({', '.join(q)}))"
            if k[1] == "timestamptz":  # it would come back in another spelling
                k = ("value", "text", k[2])
            column = self.column(table, name, "")
            table["columns"][-1] = (column, k[1] + needed + (allowed % column if allowed else ""))
            return {"column": column, "type": k[1]} | ({"secret": True} if "x-sensitivity" in schema else {})
        if k[0] == "open":
            self.open.append(f"{self.function}.{key}")
            return {"column": self.column(table, name, "jsonb" + needed), "type": "jsonb"}
        there = self.column(table, name + "_set", "boolean NOT NULL DEFAULT false")
        if k[0] == "group":
            properties = {n: v[0] for n, v in k[1].items()}
            must = {n for n, v in k[1].items() if v[2]}
            small = len(properties) <= INLINE and all(kind(resolve(v, "")[0], "")[0] == "value" for v in properties.values())
            if small:
                inside = {}
                self.members(table, inside, properties, name + "_", set())
                return {"group": inside, "set": there}
            t = self.table(name, table, "one")
            self.members(t, t["members"], properties, "", must)
            return {"table": t["name"], "set": there}
        t = self.table(re.sub(r"_(list|map|array)$", "", name), table, k[0])
        item, _, _ = resolve(k[1], "")
        ik = kind(item, "")
        if ik[0] == "group":
            self.members(t, t["members"], {n: v[0] for n, v in ik[1].items()}, "", {n for n, v in ik[1].items() if v[2]})
        else:
            t["value"] = self.holder(t, item, "value", True, key)
        return {"table": t["name"], "set": there}

    def sql(self, schema):
        out = [f"CREATE SCHEMA {schema};"]
        for t in self.tables.values():
            lines = ["id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY"]
            unique = ""
            if t["parent"]:
                lines.append(f"parent_id bigint NOT NULL REFERENCES {schema}.{t['parent']}(id) ON DELETE CASCADE")
                extra = {"one": "", "list": ", position", "map": ", key"}[t["how"]]
                lines += {"one": [], "list": ["position integer NOT NULL"], "map": ["key text NOT NULL"]}[t["how"]]
                unique = f"UNIQUE (parent_id{extra})"
            lines += [f"{c} {typ}" for c, typ in t["columns"]] + ([unique] if unique else [])
            out.append(f"CREATE TABLE {schema}.{t['name']} (\n    " + ",\n    ".join(lines) + "\n);")
        return "\n".join(out) + "\n"

    def mapping(self):
        """What the C++ of node-config needs to know."""
        out = {}
        for t in self.tables.values():
            one = {"how": t["how"] or "root", "columns": {c: typ.split(" ")[0] for c, typ in t["columns"] if c != "node" or t["parent"]}}
            one |= {"value": t["value"]} if "value" in t else {"members": t["members"]}
            out[t["name"]] = one
        return out

    # --- a document to rows and back; psycopg-like `run(sql, values) -> rows`

    def store(self, run, schema, node, document):
        self._row(run, schema, self.tables["setting"], {"node": node}, document)

    def _row(self, run, schema, table, fixed, value):
        row, later = dict(fixed), []
        if "value" in table:
            self._hold(table["value"], value, row, later)
        else:
            self._members(table["members"], value, row, later)
        names = list(row)
        rid = run(f"INSERT INTO {schema}.{table['name']} ({', '.join(names)}) VALUES ({', '.join(['%s'] * len(names))}) RETURNING id",
                  list(row.values()))[0][0]
        for name, inside in later:
            t = self.tables[name]
            if t["how"] == "one":
                self._row(run, schema, t, {"parent_id": rid}, inside)
            elif t["how"] == "list":
                for i, one in enumerate(inside):
                    self._row(run, schema, t, {"parent_id": rid, "position": i}, one)
            else:
                for key, one in inside.items():
                    self._row(run, schema, t, {"parent_id": rid, "key": key}, one)

    def _members(self, members, value, row, later):
        for key, inside in value.items():
            if key not in members:
                raise KeyError(f"{self.function}: no column for {key}")
            self._hold(members[key], inside, row, later)

    def _hold(self, holder, value, row, later):
        if "text" in holder:
            holder = holder["text" if isinstance(value, str) else "other"]
        if "column" in holder:
            row[holder["column"]] = json.dumps(value) if holder["type"] == "jsonb" else value
            return
        row[holder["set"]] = True
        if "group" in holder:
            self._members(holder["group"], value, row, later)
        else:
            later.append((holder["table"], value))

    def load(self, run, schema, node):
        return self._read(run, schema, self.tables["setting"], "node = %s", [node])[0][1]

    def _read(self, run, schema, table, where, values):
        order = {"list": "position", "map": "key"}.get(table["how"], "id")
        names = ["id"] + ([order] if order != "id" else []) + [c for c, _ in table["columns"]]
        out = []
        for found in run(f"SELECT {', '.join(names)} FROM {schema}.{table['name']} WHERE {where} ORDER BY {order}", values):
            row = dict(zip(names, found))
            if "value" in table:
                out.append((row.get("key"), self._value(run, schema, table["value"], row)))
            else:
                out.append((row.get("key"), self._object(run, schema, table["members"], row)))
        return out

    def _object(self, run, schema, members, row):
        out = {}
        for key, holder in members.items():
            if "text" in holder:
                holder = holder["text"] if row[holder["text"]["column"]] is not None else holder["other"]
            if row[holder["column"]] is not None if "column" in holder else row[holder["set"]]:
                out[key] = self._value(run, schema, holder, row)
        return out

    def _value(self, run, schema, holder, row):
        if "column" in holder:
            value = row[holder["column"]]
            if holder["type"] == "numeric" and value is not None:
                return int(value) if value == int(value) else float(value)
            return value
        if "group" in holder:
            return self._object(run, schema, holder["group"], row)
        table = self.tables[holder["table"]]
        inside = self._read(run, schema, table, "parent_id = %s", [row["id"]])
        if table["how"] == "one":
            return inside[0][1]
        return dict(inside) if table["how"] == "map" else [one for _, one in inside]


def check(url, functions):
    import psycopg
    schemas, bad = console_schemas(), 0
    with psycopg.connect(url) as db:
        db.execute(COMMON)
        db.execute("INSERT INTO common.node VALUES ('node', 'check', 0, '', 0, '')")
        run = lambda text, values: db.execute(text, values).fetchall()
        paths = [(f, p) for f in functions or sorted(schemas) for d in ("config", "deploy/docker/lab/config", "deploy/docker")
                 for p in sorted((ROOT / d).glob(f"{f}*.json")) if re.fullmatch(f"{f}(-([0-9]+|b|mtlf)|[.]compose)?", p.stem)]
        made = set()
        for function, path in paths:
            # a comment is no setting
            shipped = {k: v for k, v in json.loads(path.read_text()).items() if not k.startswith("//")}
            tables = Tables(function, schemas[function])
            schema = "check_" + snake(function)
            if schema not in made:
                db.execute(tables.sql(schema))
                made.add(schema)
            try:
                with db.transaction():
                    db.execute(f"DELETE FROM {schema}.setting")
                    tables.store(run, schema, "node", shipped)
                    back = tables.load(run, schema, "node")
                same = back == shipped
                why = "" if same else ", ".join(k for k in shipped if back.get(k) != shipped[k])
            except Exception as e:  # noqa: BLE001 - any reason is the result of the check
                same, why = False, f"{type(e).__name__}: {str(e).splitlines()[0]}"
            bad += not same
            print(f"{'same' if same else 'DIFFERENT'} {path.relative_to(ROOT)}: {len(tables.tables)} tables"
                  + (f", as text: {', '.join(tables.open)}" if tables.open else "") + (f" -- {why}" if why else ""))
        db.rollback()  # nothing stays
    return bad


def migrations(tables):
    """File -> text. A function keeps the number that it has; a new one gets the next."""
    numbers = {p.stem[5:]: int(p.name[:4]) for p in MIGRATIONS.glob("[0-9][0-9][0-9][0-9]-*.sql")}
    out = {MIGRATIONS / "0001-common.sql": COMMON}
    numbers["common"] = 1
    for function, t in tables.items():
        number = numbers.setdefault(function, max(numbers.values()) + 1)
        out[MIGRATIONS / f"{number:04d}-{function}.sql"] = f"{HEAD}{t.sql(snake(function))}"
    return out


def write(only_check):
    schemas = console_schemas()
    tables = {f: Tables(f, schemas[f]) for f in sorted(schemas) if f not in OWN_FILE}
    wanted = {**migrations(tables),
              MAPPING: json.dumps({f: t.mapping() for f, t in tables.items()}, indent=0, separators=(",", ":")) + "\n"}
    old = [p for p, text in wanted.items() if not p.is_file() or p.read_text() != text]
    for p in old:
        if only_check:
            print(f"{p.relative_to(ROOT)} is not what tools/nrm/settings_tables.py writes")
        else:
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(wanted[p])
    return bool(old) and only_check


if __name__ == "__main__":
    if sys.argv[1:2] == ["write"]:
        sys.exit(write("--check" in sys.argv))
    if len(sys.argv) < 3 or sys.argv[1] != "check":
        sys.exit(__doc__)
    sys.exit(1 if check(sys.argv[2], sys.argv[3:]) else 0)
