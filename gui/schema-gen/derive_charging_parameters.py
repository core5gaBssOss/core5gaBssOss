#!/usr/bin/env python3
"""List every parameter that a price can depend on, for the operator screens (ADR-1042).

  derive_charging_parameters.py <repo_root> <out.json>           write it
  derive_charging_parameters.py <repo_root> <out.json> --check   exit 1 if it is stale

N40: each leaf of ChargingDataRequest in the 3GPP YAML, under the name that the CHF gives it. Gy and Ro: each AVP of the
dictionary (TS 32.299), wherever it is in the message. CAP: the table of nfs/chf/src/protocol_attributes.cpp. The names that the
CHF makes itself, and the facts, come from charging-parameters.json next to this file; each of those is looked up in the source.
"""
import json
import re
import sys
from pathlib import Path

import yaml

SPECS = "specs/5G_APIs-REL-19"
N40 = "TS32291_Nchf_ConvergedCharging.yaml"


def fail(text):
    sys.exit("FAIL: " + text)


class Specs:
    def __init__(self, folder):
        self.folder, self.files = folder, {}

    def at(self, file, pointer):
        if file not in self.files:
            self.files[file] = yaml.load((self.folder / file).read_text(), Loader=getattr(yaml, "CSafeLoader", yaml.SafeLoader))
        node = self.files[file]
        for part in pointer.strip("/").split("/"):
            node = node[part]
        return node

    def leaves(self, schema, file, path=(), inside=frozenset()):
        """(path, type, values) of each value in it; "*" is any entry of a list or map."""
        if "$ref" in schema:
            other, _, pointer = schema["$ref"].partition("#")
            other = other or file
            if (other, pointer) not in inside:
                yield from self.leaves(self.at(other, pointer), other, path, inside | {(other, pointer)})
            return
        parts = [one for key in ("allOf", "oneOf", "anyOf") for one in schema.get(key, [])]
        for one in parts:
            yield from self.leaves(one, file, path, inside)
        for name, one in schema.get("properties", {}).items():
            yield from self.leaves(one, file, (*path, name), inside)
        rest = schema.get("additionalProperties")
        if isinstance(rest, dict):
            yield from self.leaves(rest, file, (*path, "*"), inside)
        if schema.get("type") == "array":
            yield from self.leaves(schema.get("items", {}), file, (*path, "*"), inside)
        elif not parts and "properties" not in schema and not isinstance(rest, dict):
            # TS29571 line 1700 (RatType) lost the line break after its last value: "- HSPA_EVOLUTION        - type: string".
            values = [next(iter(v)).split()[0] if isinstance(v, dict) else v for v in schema.get("enum", [])]
            yield path, schema.get("type", "any"), values


def n40(repo, specs):
    source = (repo / "nfs/chf/src/charging_information.cpp").read_text()
    blocks = dict(re.findall(r'CHF_DETECT\((\w+), "(\w+)"\)', source))
    found = {}
    for path, kind, values in specs.leaves(specs.at(N40, "components/schemas/ChargingDataRequest"), N40):
        if path[0] == "multipleUnitUsage":  # one usage is rated at a time
            path = path[2:]
        elif path[0].endswith("Information") and path[0] not in blocks:
            fail(f"{path[0]} is a block of the YAML that the CHF does not know")
        elif path[0] in blocks:
            path = (blocks[path[0]], *path[1:])
        one = found.setdefault(".".join(path), {"type": kind, "enum": []})
        if one["type"] != kind:
            one["type"] = "any"
        one["enum"] += [v for v in values if v not in one["enum"]]
    return [{"name": name, "type": one["type"], **({"enum": one["enum"]} if one["enum"] else {})}
            for name, one in sorted(found.items())]


def avps(repo):
    table = (repo / "libs/diameter-core/src/avp_names.cpp").read_text()
    return sorted(set(re.findall(r'\{\d+u, \d+u, "([^"]+)"\}', table)))


def cap(repo):
    source = (repo / "nfs/chf/src/protocol_attributes.cpp").read_text()
    table = re.findall(r'\{"([\d.]+)", \{"([\w-]+)"(?:, CapType::k(\w+))?\}\}', source)
    names = {tag: name for tag, name, _ in table}
    out = []
    for tag, _, kind in table:
        if any(other.startswith(tag + ".") for other in names):
            continue  # a group
        parts = tag.split(".")
        name = "CAP." + ".".join(names[".".join(parts[:n + 1])] for n in range(len(parts)))
        if kind == "Number":
            out.append({"name": name, "type": "integer"})
        elif kind == "Address":
            out.append({"name": name + ".digits", "type": "string"})
        else:
            out.append({"name": name + ".hex", "type": "string"})
    if len(out) < 40:
        fail("the table of CAP names was not understood")
    return out


def main():
    repo, target = Path(sys.argv[1]), Path(sys.argv[2])
    specs = Specs(repo / SPECS)
    own = json.loads((Path(__file__).parent / "charging-parameters.json").read_text())
    engine = "".join((repo / "nfs/chf/src" / f).read_text() for f in ("charging_information.cpp", "protocol_attributes.cpp"))
    for one in own["common"]:
        if f'["{one["name"]}"]' not in engine:
            fail(f'{one["name"]} is in charging-parameters.json, but the CHF has no such parameter')
        if schema := one.pop("schema", None):
            values = [v for _, _, enum in specs.leaves(specs.at("TS29571_CommonData.yaml", "components/schemas/" + schema),
                                                       "TS29571_CommonData.yaml") for v in enum]
            one["enum"] = values or fail(f"{schema} has no values")
    sources = [p for d in ("nfs", "config") for p in (repo / d).rglob("*") if p.suffix in (".cpp", ".hpp", ".json")]
    text = "".join(p.read_text(errors="replace") for p in sources)
    for one in own["facts"]:
        if one["from"] != "a partner" and f'"{one["name"].removeprefix("counter.")}"' not in text:
            fail(f'nobody tells the fact {one["name"]}')
        one["name"] = "fact." + one["name"]
    result = {"$comment": "Generated by gui/schema-gen/derive_charging_parameters.py (ADR-1042). Do not edit.",
              "common": own["common"], "facts": own["facts"], "n40": n40(repo, specs), "avps": avps(repo), "cap": cap(repo)}
    lines = ["{"]
    for i, (key, value) in enumerate(result.items()):
        end = "," if i + 1 < len(result) else ""
        if isinstance(value, str):
            lines.append(f"{json.dumps(key)}: {json.dumps(value)}{end}")
        else:
            lines += [f"{json.dumps(key)}: ["] + [json.dumps(v, separators=(",", ":")) + ("," if n + 1 < len(value) else "")
                                                  for n, v in enumerate(value)] + ["]" + end]
    out = "\n".join(lines) + "\n}\n"
    if "--check" in sys.argv:
        if not target.exists() or target.read_text() != out:
            fail(f"{target} is stale: run {Path(__file__).name} without --check")
    else:
        target.write_text(out)
    print(f'{len(result["n40"])} of N40, {len(result["avps"])} AVPs, {len(result["cap"])} of CAP, {len(own["common"])} of the CHF, '
          f'{len(own["facts"])} facts')


if __name__ == "__main__":
    main()
