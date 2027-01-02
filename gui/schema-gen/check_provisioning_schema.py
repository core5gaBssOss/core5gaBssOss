#!/usr/bin/env python3
"""Cross-check the GUI's customer-order schema against bss/provisioning's real source (ADR-0421).

The provisioning request is the project's own OAM API: no generated DTO exists, so the schema is
hand-transcribed. This check re-derives, independently, from the C++ and SQL the service actually
runs:
  * every key the service reads (jval(obj,"k") / obj.value("k", ...)), per nested object;
  * every validation regex, and which field it is matched against;
  * which fields are required (validated unconditionally, not behind `!x.empty() &&`);
  * the segment / chargingMode enums from the charging DB CHECK constraints.
and fails if the schema disagrees in any direction (a key the service ignores is as wrong as a key
the schema is missing).

Usage: check_provisioning_schema.py <repo_root>
"""

from __future__ import annotations

import json
import re
import sys
from pathlib import Path

STORE = "bss/provisioning/src/provisioning_store.cpp"
SCHEMA = "gui/web/src/schemas/provisioning-customer-order.schema.json"
CHANGE_SOURCE = "bss/provisioning/src/customer_change.cpp"  # ADR-0876
LIMIT_SCHEMA = "gui/web/src/schemas/provisioning-company-limit.schema.json"
CONSENT_SCHEMA = "gui/web/src/schemas/provisioning-consent.schema.json"
CHANGE_SCHEMA = "gui/web/src/schemas/provisioning-customer-change.schema.json"
SUBSCRIBER_SQL = "deploy/db/charging/20-subscriber.sql"


def fail(msg: str) -> None:
    print(f"FAIL: {msg}", file=sys.stderr)
    sys.exit(1)


def keys_read(src: str) -> dict[str, set[str]]:
    """Map schema object path ('' = root) -> set of keys the service reads from it."""
    # `const json indiv = request.value("individual", ...)` binds a C++ variable to a sub-object.
    var_to_path = {"request": ""}
    for var, key in re.findall(r"const\s+json\s+(\w+)\s*=\s*request\.value\(\"(\w+)\"", src):
        var_to_path[var] = key
    out: dict[str, set[str]] = {p: set() for p in var_to_path.values()}
    for var, key in re.findall(r"jval\((\w+),\s*\"(\w+)\"", src):
        if var in var_to_path:
            out[var_to_path[var]].add(key)
    for var, key in re.findall(r"\b(\w+)\.value\(\"(\w+)\"", src):
        if var in var_to_path:
            out[var_to_path[var]].add(key)
    return out


def keys_of_owners(repo: Path) -> dict[str, set[str]]:
    """What the owners of customers and balances read from the parts that the service hands on (ADR-1084)."""
    customers = (repo / "bss/subscriber-management/src/customer_orders.cpp").read_text()
    balances = (repo / "bss/balance-management/src/order_balances.cpp").read_text()
    return {
        "individual": set(re.findall(r'text\(person, "(\w+)"', customers)),
        "initialBalance": set(re.findall(r'\binitial\.value\("(\w+)"', balances)),
    }


def regex_checks(src: str) -> tuple[dict[str, str], set[str]]:
    """field path -> regex literal, and the set of fields validated unconditionally."""
    literals = dict(re.findall(r"std::regex\s+(\w+)\(\"([^\"]+)\"\)", src))
    patterns: dict[str, str] = {}
    required: set[str] = set()
    for guard, expr, rx in re.findall(
        r"(!\s*[\w.]+\.empty\(\)\s*&&\s*)?!std::regex_match\(([\w.]+),\s*(\w+)\)", src
    ):
        field = expr.replace("spec.sim.", "sim.")
        if rx not in literals:
            fail(f"regex variable {rx} has no literal in {STORE}")
        patterns[field] = literals[rx]
        if not guard:
            required.add(field)
    return patterns, required


def check_enum(schema_prop: dict, sql: str, column: str) -> None:
    m = re.search(rf"CHECK\s*\(\s*{column}\s+IN\s*\(([^)]*)\)", sql)
    if m is None:
        fail(f"no CHECK constraint on {column} in {SUBSCRIBER_SQL}")
    allowed = re.findall(r"'([^']+)'", m.group(1))
    if schema_prop.get("enum") != allowed:
        fail(f"enum for {column}: schema {schema_prop.get('enum')} != DB CHECK {allowed}")


def check_change(repo: Path) -> int:
    """The same for the order that changes a customer: keys, patterns, actions, required."""
    src = (repo / CHANGE_SOURCE).read_text()
    schema = json.loads((repo / CHANGE_SCHEMA).read_text())
    props = schema["properties"]
    keys = set(re.findall(r'text\(request, "(\w+)"\)', src))
    sharing = (repo / "bss/provisioning/src/included_amounts.cpp").read_text()  # ADR-1006
    keys |= set(re.findall(r'request\.find\("(\w+)"\)', sharing))
    member = re.search(r'kImsiSupi\("([^"]+)"\)', sharing)
    if member is None or props["members"]["items"].get("pattern") != member.group(1):
        fail("customerChange.members: pattern differs from the service")
    units = {"unit"} | set(re.findall(r'unit == "(\w+)"', (repo / "libs/bss-sid/include/bss_sid/included_amount.hpp").read_text()))
    if sorted(props["memberLimits"]["additionalProperties"]["properties"]["unit"]["enum"]) != sorted(units):
        fail(f"customerChange.memberLimits: units differ from the service {sorted(units)}")
    if set(props) != keys:
        fail(f"customerChange: schema {sorted(props)} != service reads {sorted(keys)}")
    literals = dict(re.findall(r'std::regex\s+(\w+)\("([^"]+)"\)', src))
    for field, name in (("supi", "kImsiSupi"), ("idempotencyKey", "kKey")):
        if props[field].get("pattern") != literals.get(name):
            fail(f"customerChange.{field}: pattern differs from {name}")
    table = re.search(r"transitions\(\) \{(.*?)\n\}", src, re.S)
    actions = re.findall(r'\{"(\w+)", \{\{', table.group(1) if table else "")
    if not actions or sorted(props["action"]["enum"]) != sorted(actions):
        fail(f"customerChange.action: schema {props['action']['enum']} != service {actions}")
    if sorted(schema["required"]) != ["action", "idempotencyKey", "supi"]:
        fail("customerChange: idempotencyKey, supi and action are what the service always needs")
    return len(keys)


def check_company_limit(repo: Path) -> int:
    """ADR-0987: the keys and the periods the service takes."""
    src = (repo / "bss/balance-management/src/company_limits.cpp").read_text()
    schema = json.loads((repo / LIMIT_SCHEMA).read_text())
    known = re.search(r"kKnown\{([^}]*)\}", src)
    keys = re.findall(r'"(\w+)"', known.group(1)) if known else []
    if sorted(schema["properties"]) != sorted(keys):
        fail(f"companyLimit: schema {sorted(schema['properties'])} != service reads {sorted(keys)}")
    periods = re.findall(r'period != "(\w+)"', src)
    if sorted(schema["properties"]["period"]["enum"]) != sorted(periods):
        fail(f"companyLimit.period: schema differs from the service {periods}")
    return len(keys)


def check_consent(repo: Path) -> int:
    """ADR-1065: the purposes that the service takes."""
    src = (repo / "bss/provisioning/src/consent.cpp").read_text()
    schema = json.loads((repo / CONSENT_SCHEMA).read_text())
    keys = re.findall(r'\{"(\w+)", "[A-Z_]+"\}', src)
    if not keys or sorted(schema["properties"]) != sorted([*keys, "supi"]):
        fail(f"consent: schema {sorted(schema['properties'])} != service reads {sorted(keys)}")
    return len(keys)


def main(argv: list[str]) -> int:
    repo = Path(argv[1]) if len(argv) > 1 else Path(".")
    src = (repo / STORE).read_text()
    schema = json.loads((repo / SCHEMA).read_text())
    sql = (repo / SUBSCRIBER_SQL).read_text()

    # 1. keys: the schema's property set per object must equal what the service reads.
    read = keys_read(src)
    for path, keys in keys_of_owners(repo).items():
        read[path] = read.get(path, set()) | keys
    for path, keys in read.items():
        node = schema if path == "" else schema["properties"].get(path)
        if node is None:
            fail(f"service reads object '{path}' but the schema has no such property")
        props = set(node.get("properties", {}))
        expected = set(keys)
        if path == "":
            # sub-objects are read via request.value("x", ...) and appear as keys of the root
            expected |= {p for p in read if p}
        if props != expected:
            fail(f"object '{path or '<root>'}': schema {sorted(props)} != service reads {sorted(expected)}")

    # 2. patterns + 3. required.
    patterns, required = regex_checks(src)
    if not patterns:
        fail("found no regex validation in the store -- the parser no longer matches the source")
    for field, rx in patterns.items():
        parts = field.split(".")
        node = schema
        for p in parts:
            node = node["properties"][p]
        if node.get("pattern") != rx:
            fail(f"{field}: schema pattern {node.get('pattern')!r} != service regex {rx!r}")
    for field in required:
        parts = field.split(".")
        parent = schema
        for p in parts[:-1]:
            if p not in parent.get("required", []):
                fail(f"{field} is validated unconditionally, so '{p}' must be required")
            parent = parent["properties"][p]
        if parts[-1] not in parent.get("required", []):
            fail(f"{field} is validated unconditionally but not required in the schema")
    # nothing may be required that the service does not require
    declared = {r for r in schema.get("required", [])}
    declared |= {f"sim.{r}" for r in schema["properties"]["sim"].get("required", [])}
    derived = required | {f.split(".")[0] for f in required}
    if declared != derived:
        fail(f"required: schema {sorted(declared)} != service {sorted(derived)}")

    # 4. enums from the DB CHECK constraints.
    check_enum(schema["properties"]["segment"], sql, "account_kind")
    check_enum(schema["properties"]["chargingMode"], sql, "charging_mode")

    # 5. secrets are marked writeOnly (drives the GUI's masked, never-echoed input).
    for field in ("k", "opc"):
        if schema["properties"]["sim"]["properties"][field].get("writeOnly") is not True:
            fail(f"sim.{field} must be writeOnly")

    print(f"{CONSENT_SCHEMA}: consistent with its service ({check_consent(repo)} purposes)")
    print(f"{LIMIT_SCHEMA}: consistent with its service ({check_company_limit(repo)} keys)")
    print(f"{CHANGE_SCHEMA}: consistent with {CHANGE_SOURCE} ({check_change(repo)} keys)")
    print(f"{SCHEMA}: consistent with {STORE} and {SUBSCRIBER_SQL} "
          f"({sum(len(v) for v in read.values())} keys, {len(patterns)} patterns)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
