#!/usr/bin/env python3
"""Each setting that a program is shipped with has a field on the console (and so a column in
PostgreSQL). Without this, a setting that is in config/ and not in the schema cannot be changed by an
operator, and node-config refuses the whole document of that function (ADR-1112)."""
import json, os, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def missing(value, schema, defs, path):
    while isinstance(schema, dict) and "$ref" in schema:
        schema = defs.get(schema["$ref"].split("/")[-1], {})
    if not isinstance(schema, dict):
        return
    if isinstance(value, dict):
        if schema.get("additionalProperties") is not False:
            return  # free keys
        for key, inner in value.items():
            if key.startswith(("//", "_comment")):
                continue
            if key not in schema.get("properties", {}):
                yield f"{path}{key}"
            else:
                yield from missing(inner, schema["properties"][key], defs, f"{path}{key}.")
    elif isinstance(value, list):
        for one in value:
            yield from missing(one, schema.get("items"), defs, path)


faults = []
for name in sorted(os.listdir(f"{ROOT}/config")):
    of = f"{ROOT}/gui/web/src/schemas/nf-config/{name[:-5]}.schema.json"
    if name.endswith(".json") and os.path.exists(of):
        schema = json.load(open(of))
        faults += [f"{name}: {one}" for one in missing(json.load(open(f"{ROOT}/config/{name}")), schema,
                                                       schema.get("$defs", schema.get("definitions", {})), "")]
if faults:
    sys.exit("settings without a field on the console (gui/schema-gen/overlay-nf-config.json):\n  " + "\n  ".join(sorted(set(faults))))
