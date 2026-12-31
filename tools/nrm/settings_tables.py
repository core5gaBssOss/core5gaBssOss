#!/usr/bin/env python3
"""The settings of a function as normalized tables, and how its document is taken apart and put together (ADR-1053).

  settings_tables.py check postgresql://... amf smf ...   the shipped settings go through real tables and come back the same

A table has: name, parent, many (a row for each entry), and members: document key -> what holds it
  {"column": c}      a value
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


class Tables:
    def __init__(self, function, schema):
        self.function, self.tables, self.open = function, {}, []
        root = self.table("setting", None, None)
        root["columns"].append(("node", "text NOT NULL UNIQUE"))
        self.members(root, root["members"], schema["properties"], "", set(schema.get("required") or []))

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
            column = self.column(table, name, "")
            table["columns"][-1] = (column, k[1] + needed + (allowed % column if allowed else ""))
            return {"column": column, "type": k[1]}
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
        run = lambda text, values: db.execute(text, values).fetchall()
        for function in functions or sorted(schemas):
            path = ROOT / "config" / f"{function}.json"
            if not path.is_file():
                continue
            shipped = json.loads(path.read_text())
            tables = Tables(function, schemas[function])
            schema = "check_" + snake(function)
            db.execute(tables.sql(schema))
            try:
                with db.transaction():
                    tables.store(run, schema, "node", shipped)
                    back = tables.load(run, schema, "node")
                same = back == shipped
                why = "" if same else ", ".join(k for k in shipped if back.get(k) != shipped[k])
            except Exception as e:  # noqa: BLE001 - any reason is the result of the check
                same, why = False, f"{type(e).__name__}: {str(e).splitlines()[0]}"
            bad += not same
            print(f"{'same' if same else 'DIFFERENT'} {function}: {len(tables.tables)} tables"
                  + (f", as text: {', '.join(tables.open)}" if tables.open else "") + (f" -- {why}" if why else ""))
        db.rollback()  # nothing stays
    return bad


if __name__ == "__main__":
    if len(sys.argv) < 3 or sys.argv[1] != "check":
        sys.exit(__doc__)
    sys.exit(1 if check(sys.argv[2], sys.argv[3:]) else 0)
