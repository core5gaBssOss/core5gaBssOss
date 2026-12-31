#!/usr/bin/env python3
"""List what a rule of `told_parameters` can name, for the operator screens (ADR-1051).

  derive_told_parameters.py <repo_root> <out.json>           write it
  derive_told_parameters.py <repo_root> <out.json> --check   exit 1 if it is stale

Operations: those that a function registers with add_route() in its source, so none is offered that it does not have. Their bodies
and query parameters come from the 3GPP YAML that has the same operation. Messages of NGAP, NAS, PFCP and SIP: from
message-parameters.json, which a test compares with the program.

Out: {"functions": {function: {operation: {"path": [...], "query": [...], "request": type, "response": type, "message": type}}},
      "types": {type: {member: type, or null for a value}}}. The member of a list is "0", of a map "{key}".
"""
import json
import re
import sys
from collections import defaultdict
from pathlib import Path
from urllib.parse import unquote

import yaml

SPECS = "specs/5G_APIs-REL-19"
MESSAGES = {"amf": ["NGAP", "NAS"], "smf": ["PFCP"], "pcscf": ["SIP"]}
METHODS = ("get", "post", "put", "patch", "delete")
TEXT = r'"((?:[^"\\]|\\.)*)"'


def arguments(text, at):
    """The first two arguments after the parenthesis at `at`."""
    out, depth, current, quote, i = [], 0, "", None, at + 1
    while i < len(text) and len(out) < 2:
        c = text[i]
        if quote:
            if c == "\\":
                current += c
                i += 1
                c = text[i]
            elif c == quote:
                quote = None
        elif c in "\"'":
            quote = c
        elif c in "([{":
            depth += 1
        elif c in ")]}":
            if depth == 0:
                break
            depth -= 1
        elif c == "," and depth == 0:
            out.append(current)
            current = ""
            i += 1
            continue
        current += c
        i += 1
    return out


class Source:
    """The constants of a function's source, to read a path such as std::string(kApiRoot) + "/x"."""

    def __init__(self, folder):
        files = sorted(p for p in folder.rglob("*") if p.suffix in (".cpp", ".hpp"))
        self.text = re.sub(r"(?m)^\s*//.*$", "", "\n".join(p.read_text(errors="replace") for p in files))
        self.names = defaultdict(list)
        found = r"(?:auto|std::string|char\s*\*|string_view)\s+(\w+)\s*(?:=\s*([^;]{1,300});|[({]([^;]{1,300})[)}]\s*;)"
        for m in re.finditer(found, self.text):
            self.names[m[1]].append((m.start(), m[2] or m[3]))

    def value(self, expression, at, depth=0):
        out = ""
        for part in re.split(r'\+(?=(?:[^"]*"[^"]*")*[^"]*$)', re.sub(r"\s+", " ", expression)):
            part = part.strip()
            if wrapped := re.fullmatch(r"std::string(?:_view)?\s*[({](.*)[)}]", part):
                part = wrapped[1].strip()
            if re.fullmatch(rf"(?:{TEXT}\s*)+", part):
                out += "".join(re.findall(TEXT, part))
                continue
            name = part.split("::")[-1]
            if depth > 6 or not re.fullmatch(r"[\w:]+", part) or name not in self.names:
                return None
            before = [one for one in self.names[name] if one[0] < at] or self.names[name][:1]
            one = self.value(before[-1][1], before[-1][0], depth + 1)
            if one is None:
                return None
            out += one
        return out

    def routes(self):
        """(method, path) of each add_route(), and those whose path is only known while it runs."""
        known, unknown = set(), []
        for m in re.finditer(r"\badd_route\s*\(", self.text):
            given = arguments(self.text, m.end() - 1)
            if len(given) < 2 or "std::string method" in given[0]:
                continue
            method, path = (self.value(one, m.start()) for one in given)
            if method and path:
                known.add((method.upper(), path))
            else:
                unknown.append(re.sub(r"\s+", " ", given[1]).strip()[:60])
        return known, unknown


class Types:
    """The schemas of the YAML files as types with members."""

    def __init__(self, folder):
        self.folder, self.files, self.types, self.names = folder, {}, {}, {}

    def file(self, name):
        if name not in self.files:
            self.files[name] = yaml.load((self.folder / name).read_text(),
                                         Loader=getattr(yaml, "CSafeLoader", yaml.SafeLoader))
        return self.files[name]

    def at(self, name, pointer):
        node = self.file(name)
        for part in unquote(pointer).strip("/").split("/"):
            node = node[part.replace("~1", "/").replace("~0", "~")]
        return node

    def resolve(self, node, name):
        while "$ref" in node:
            other, _, pointer = node["$ref"].partition("#")
            name = other or name
            node = self.at(name, pointer)
        return node, name

    def members(self, schema, file, into, inside=frozenset()):
        if "$ref" in schema:
            key = (schema["$ref"], file)
            if key in inside:
                return
            node, other = self.resolve(schema, file)
            self.members(node, other, into, inside | {key})
            return
        for key in ("allOf", "oneOf", "anyOf"):
            for one in schema.get(key, []):
                self.members(one, file, into, inside)
        for name, one in (schema.get("properties") or {}).items():
            value = self.type(one, file)
            into[name] = value if value is not None else into.get(name)
        if isinstance(rest := schema.get("additionalProperties"), dict):
            into["{key}"] = self.type(rest, file)
        if schema.get("type") == "array":
            into["0"] = self.type(schema.get("items", {}), file)

    def type(self, schema, file):
        """The name of its type, or None for a value."""
        name = None
        if "$ref" in schema and "allOf" not in schema:
            other, _, pointer = schema["$ref"].partition("#")
            place = (other or file, pointer)
            if place in self.names:
                return self.names[place]
            name = pointer.rsplit("/", 1)[-1]
            if name in self.types:
                name += "@" + re.match(r"(?:TS)?(\w+?)_", place[0] + "_")[1]
            while name in self.types:
                name += "'"
            self.names[place] = name
            self.types[name] = {}  # so that one that contains itself ends
        into = {}
        self.members(schema, file, into)
        if not into:
            if name:
                self.names[place] = None
                del self.types[name]
            return None
        if name is None:
            same = json.dumps(into, sort_keys=True)
            name = self.names.setdefault(("inline", same), f"inline{len(self.names)}")
        self.types[name] = into
        return name

    def body(self, node, file):
        """The type of the JSON in a request or an answer; of a multipart one its JSON part."""
        node, file = self.resolve(node, file)
        for kind, content in (node.get("content") or {}).items():
            schema = content.get("schema", {})
            if kind.startswith("multipart/"):
                schema, file = self.resolve(schema, file)
                parts = schema.get("properties", {})
                schema = parts.get("jsonData") or next(iter(parts.values()), {})
            elif "json" not in kind:
                continue
            return self.type(schema, file)
        return None


def same(path):
    return re.sub(r"\{[^}]*\}", "{}", path).rstrip("/")


def main():
    repo, target = Path(sys.argv[1]), Path(sys.argv[2])
    types = Types(repo / SPECS)
    wanted, functions, left = defaultdict(list), {}, {}
    for folder in sorted((repo / "nfs").iterdir()):
        if not (folder / "src").is_dir():
            continue
        known, unknown = Source(folder / "src").routes()
        known = {one for one in known if one[0].lower() in METHODS}  # what a rule can name
        if known:
            functions[folder.name] = {}
        for method, path in sorted(known, key=lambda one: (one[1], one[0])):
            entry = functions[folder.name][f"{method} {path}"] = {"path": re.findall(r"\{([^}*]+)\}", path)}
            wanted[(method.lower(), same(path))].append(entry)
        if unknown:
            left[folder.name] = unknown
    found = set()
    for file in sorted(p.name for p in (repo / SPECS).glob("*.yaml")):
        text = (repo / SPECS / file).read_text()
        roots = re.findall(r"url:\s*['\"]?\{apiRoot\}(/[^\s'\"]*)", text)
        if not roots or not any(same(root) in path for root in roots for _, path in wanted):
            continue
        for path, item in (types.file(file).get("paths") or {}).items():
            item, where = types.resolve(item, file)  # the UDR's are in files of their own
            for method in METHODS:
                key = (method, same(roots[0].rstrip("/") + path))
                if method not in item or key not in wanted or key in found:
                    continue
                found.add(key)
                operation = item[method]
                query = []
                for one in item.get("parameters", []) + operation.get("parameters", []):
                    one, _ = types.resolve(one, where)
                    if one.get("in") == "query":
                        query.append(one["name"])
                shape = {"query": sorted(set(query)), "request": types.body(operation.get("requestBody", {}), where)}
                good = [str(code) for code in operation["responses"] if str(code).startswith("2")]
                answers = [types.body(operation["responses"].get(code) or operation["responses"][int(code)], where)
                           for code in sorted(good)]
                shape["response"] = next((one for one in answers if one), None)
                for entry in wanted[key]:
                    entry.update({k: v for k, v in shape.items() if v})
    messages = json.loads((Path(__file__).parent / "message-parameters.json").read_text())
    for function, protocols in MESSAGES.items():
        for protocol in protocols:
            of = messages[protocol]
            types.types.update({f"{protocol} {name}": {m: t and f"{protocol} {t}" for m, t in members.items()}
                                for name, members in of["types"].items()})
            for name, kind in of["messages"].items():
                functions[function][f"{protocol} {name}"] = {"message": f"{protocol} {kind}"}
    # Only what an operation leads to.
    used, todo = set(), [one.get(part) for all_ in functions.values() for one in all_.values()
                         for part in ("request", "response", "message")]
    while todo:
        name = todo.pop()
        if name and name not in used:
            used.add(name)
            todo += types.types[name].values()
    out = json.dumps({"functions": functions, "types": {k: v for k, v in sorted(types.types.items()) if k in used}},
                     sort_keys=False, separators=(",", ":")) + "\n"
    total = sum(map(len, functions.values()))
    if "--check" in sys.argv:
        if not target.is_file() or target.read_text() != out:
            sys.exit(f"FAIL: {target} is stale; run {Path(__file__).name} without --check")
        return
    target.write_text(out)
    bodies = sum(any(k != "path" for k in one) for all_ in functions.values() for one in all_.values())
    print(f"{total} operations and messages of {len(functions)} functions, {bodies} with their parameters, {len(used)} types; "
          f"to be typed: {sum(map(len, left.values()))} operations of {', '.join(left)}")


if __name__ == "__main__":
    main()
