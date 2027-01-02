#!/usr/bin/env python3
"""Derive one JSON Schema per NF / BSS service from its real static configuration (ADR-0425).

Source of truth, per component: config/<name>.json (the keys and value types an operator can set
today) plus the component's own C++ source (which keys it reads, how, and with which env
override). Nothing is typed by hand:

  * every property comes from a key present in config/<name>.json -- the schema never adds one;
  * `type` is inferred from the current value (int -> integer, float -> number, ...), nested
    objects/arrays recursively; nested objects are closed (additionalProperties: false);
  * `required` = top-level keys the source reads with nf_config::require<T>(config, "key", ...),
    which exits the process when the key is missing (no in-source default exists, ADR-0077);
  * `x-env-override` = the env var named in that require<>() call;
  * `x-cpp-type` = the T of require<T>, when present;
  * `x-sensitivity: credential` for keys whose name or value marks a credential (see
    is_credential) -- the GUI masks these and the BFF never audits them in clear;
  * `x-review` lists what the derivation could NOT establish: keys in the file that no source
    line visibly reads, and nested objects whose map-vs-struct meaning is unverified. Those are
    questions for review, not guesses.

Usage:
  derive_nf_config_schemas.py <repo_root> <out_dir>            write <out_dir>/<name>.schema.json
  derive_nf_config_schemas.py <repo_root> <out_dir> --check    exit 1 if any output is stale
  derive_nf_config_schemas.py <repo_root> <out_dir> --matrix   print the coverage matrix (markdown)
"""

from __future__ import annotations

import json
import re
import sys
from pathlib import Path

SEARCH_ROOTS = ["nfs", "bss", "tools"]
# Components whose directory name differs from the config file's name.
DIR_OVERRIDES = {"oam-gui-bff": ["gui/bff"], "oam-pm": ["simulators/oam-pm"]}  # ADR-0740
# Shared readers: keys read by libraries on the NF's behalf (sbi_core::read_tps_limit).
SHARED_SOURCES = ["libs/sbi-core/src/rate_limit.cpp", "libs/sbi-core/include/sbi_core/rate_limit.hpp",
                  "libs/nf-config/include/nf_config/nf_config.hpp"]

REQUIRE_RE = re.compile(
    r'require<\s*([^>]+?)\s*>\(\s*\w+\s*,\s*"([A-Za-z0-9_]+)"\s*(?:,\s*"([A-Z0-9_]+)")?')
# ADR-0355's nf_config::optional<T>(config, "key", "ENV"): read, typed, env-overridable, not required.
OPTIONAL_RE = re.compile(
    r'nf_config::optional<\s*([^>]+?)\s*>\(\s*\w+\s*,\s*"([A-Za-z0-9_]+)"\s*(?:,\s*"([A-Z0-9_]+)")?')
READ_RE = re.compile(r'\.(?:value|at|contains|find|count)\(\s*"([A-Za-z0-9_]+)"|\[\s*"([A-Za-z0-9_]+)"\s*\]')
# Category (c) of ADR-0425: where a component's subscriber / policy / product DATA is managed.
# Hand-maintained knowledge, NOT derived -- each entry names an API that exists in this repository
# today; "none found -- review" means we looked and found no management surface; "not assessed"
# means nobody has looked yet. Never fill a gap by guessing.
DATA_SURFACES = {
    "product-catalog": "TMF620 (ProductOffering/Price/Specification)",
    "chf": "tariffs/rating = TMF620 catalog data (product-catalog)",
    "balance-management": "TMF654 buckets",
    "subscriber-management": "TMF632 parties",
    "roaming-interconnect": "TMF651 agreements",
    "provisioning": "OAM customerOrder API (ADR-0382)",
    "udr": "Nudr_DataRepository (R19 YAML) + OAM provisioning API (ADR-0382)",
    "nrf": "Nnrf_NFManagement registrations (runtime, by NFs)",
    "eir": "config `equipment_lists` (ADR-0894)",
    "nssf": "none found -- review (slice configuration)",
}

CRED_NAME_RE = re.compile(r"(password|passwd|secret|token|database_url|redis_url|_dsn)$|^(password|secret)")


def source_dirs(repo: Path, name: str) -> list[Path]:
    if name in DIR_OVERRIDES:
        return [repo / d for d in DIR_OVERRIDES[name]]
    return [repo / r / name for r in SEARCH_ROOTS if (repo / r / name).is_dir()]


def scan(repo: Path, name: str):
    required: dict[str, dict] = {}
    optional: dict[str, dict] = {}
    read: set[str] = set()
    files = []
    for d in source_dirs(repo, name):
        files += [p for p in d.rglob("*") if p.suffix in (".cpp", ".hpp", ".h")]
    files += [repo / s for s in SHARED_SOURCES if (repo / s).exists()]
    for f in sorted(files):
        text = f.read_text(errors="replace")
        for cpp_type, key, env in REQUIRE_RE.findall(text):
            required[key] = {"cpp": cpp_type.strip(), "env": env or None}
            read.add(key)
        for cpp_type, key, env in OPTIONAL_RE.findall(text):
            optional.setdefault(key, {"cpp": cpp_type.strip(), "env": env or None})
            read.add(key)
        for a, b in READ_RE.findall(text):
            read.add(a or b)
    return required, optional, read, files


def is_credential(key: str, value) -> bool:
    if CRED_NAME_RE.search(key):
        return True
    # A URL carrying user:password@ is a credential whatever the key is called.
    return isinstance(value, str) and re.match(r"^[a-z][a-z0-9+.-]*://[^/@\s]+:[^/@\s]+@", value) is not None


# TS 33.401 / TS 35.206 names of a subscriber's long-term keys, as config/hss.json spells them.
SIM_KEYS = {"k", "op", "opc"}


def nested_schema(key: str, value, path: str, review: list[str]) -> dict:
    schema = value_schema(value, path, review)
    if isinstance(value, str) and (key in SIM_KEYS or is_credential(key, value)):
        schema["x-sensitivity"] = "credential"
    return schema


def merge_entries(a: dict, b: dict) -> dict:
    """The keys of both, at every level: an entry of a list may lack what another one has."""
    out = {**a, **b}
    for key in a.keys() & b.keys():
        if isinstance(a[key], dict) and isinstance(b[key], dict):
            out[key] = merge_entries(a[key], b[key])
    return out


def value_schema(value, path: str, review: list[str]) -> dict:
    if isinstance(value, bool):
        return {"type": "boolean"}
    if isinstance(value, int):
        return {"type": "integer"}
    if isinstance(value, float):
        return {"type": "number"}
    if isinstance(value, str):
        return {"type": "string"}
    if value is None:
        review.append(f"{path}: null in the file, type unknown")
        return {}
    if isinstance(value, list):
        if not value:
            review.append(f"{path}: empty array, item type unknown")
            return {"type": "array"}
        items = [value_schema(v, path + "[]", []) for v in value]
        if all(isinstance(v, dict) for v in value):
            merged: dict = {}
            for v in value:
                merged = merge_entries(merged, v)
            return {"type": "array", "items": value_schema(merged, path + "[]", review)}
        return {"type": "array", "items": items[0]}
    if isinstance(value, dict):
        review.append(f"{path}: nested object shape inferred from current values "
                      "(map-vs-struct meaning unverified; new keys refused until reviewed)")
        return {
            "type": "object",
            "additionalProperties": False,
            "properties": {k: nested_schema(k, v, f"{path}.{k}", review) for k, v in value.items()},
        }
    raise SystemExit(f"{path}: unsupported JSON value {value!r}")


OVERLAY = Path(__file__).with_name("overlay-nf-config.json")
HERE = Path(__file__).resolve().parent
HELP = Path(__file__).with_name("setting-help.txt")  # what a setting does, where the overlay has no title


def resolve_yaml_ref(specs: Path, ref: str) -> dict:
    """Inline a 3GPP OpenAPI schema (all $refs, across files) into one self-contained JSON Schema.
    YAML is prime for API shape (ADR-0250): where a config value IS a 3GPP data type, its schema comes
    from the YAML, never from one example in the config file. Descriptions and examples are dropped
    (size); a reference cycle is cut to an open object so the result stays finite."""
    import yaml  # local: only the overlay path needs it

    cache: dict = {}

    def load(name):
        if name not in cache:
            cache[name] = yaml.safe_load((specs / name).read_text(encoding="utf-8"))
        return cache[name]

    def walk(node, cur, stack):
        if isinstance(node, dict):
            if "$ref" in node:
                name, _, ptr = node["$ref"].partition("#")
                name = name or cur
                key = (name, ptr)
                if key in stack:
                    return {}
                target = load(name)
                for part in ptr.lstrip("/").split("/"):
                    target = target[part]
                return walk(target, name, stack | {key})
            return {k: walk(v, cur, stack) for k, v in node.items()
                    if k not in ("description", "example", "examples")}
        if isinstance(node, list):
            return [walk(x, cur, stack) for x in node]
        return node

    name, _, ptr = ref.partition("#")
    return walk({"$ref": f"{name}#{ptr}"}, name, frozenset())


def resolve_inline(repo: Path, node):
    """In a hand-reviewed schema, {"$yaml": "<file>#<pointer>"} stands for that 3GPP type, and
    "$without" lists members the component fills in itself."""
    if isinstance(node, list):
        return [resolve_inline(repo, n) for n in node]
    if not isinstance(node, dict):
        return node
    if "$yaml" not in node:
        return {k: resolve_inline(repo, v) for k, v in node.items()}
    out = resolve_yaml_ref(repo / "specs" / "5G_APIs-REL-19", node["$yaml"])
    for name in node.get("$without", []):
        del out["properties"][name]
        out["required"] = [r for r in out.get("required", []) if r != name]
    out["x-yaml"] = node["$yaml"]
    return out


# Settings the general operator screens show but never change: lawful interception belongs to the
# LI administration (TS 33.127 keeps it apart from network operation).
LOCKED = {"li_poi": "lawful interception: changed by the LI administration only"}
# The console cannot change who may use the console (ADR-1022).
OWN_ACCESS = "decides who may use this console: changed in its own configuration only"
LOCKED_OF = {"oam-gui-bff": dict.fromkeys(
    ["oidc", "nf_config", "operator_ca_path", "server_cert_path", "server_key_path", "client_cert_path",
     "client_key_path", "service_ca_path", "iam_database_url", "audit_chain_key"], OWN_ACCESS)}

# What the console calls each component, by group (ADR-1022). Hand-maintained.
NODES = {
    "Core network": {
        "nrf": "Repository: knows every network function", "amf": "Access and mobility", "smf": "Session management", "mbsmf": "Broadcast and multicast sessions", "mbstf": "Files and streams of broadcasts", "msgin5g": "Messages between applications and devices", "msggw": "Messages to phones and devices", "mmtel": "Calls of applications", "mbsf": "Planned broadcasts of content providers",
        "upf": "User plane: carries the data", "pcf": "Policy", "udm": "Subscriber data management",
        "udr": "Subscriber data store", "ausf": "Authentication server", "nssf": "Network slice selection",
        "nsacf": "Network slice admission", "nssaaf": "Slice-specific authentication", "bsf": "Session binding",
        "scp": "Service communication proxy", "sepp": "Roaming security edge", "eir": "Equipment register",
        "udsf": "Unstructured data store", "ucmf": "Radio capability store", "aanf": "AKMA anchor",
        "gba-bsf": "Bootstrapping server", "easdf": "Edge DNS", "tsctsf": "Time-sensitive networking",
        "lmf": "Location management", "gmlc": "Location gateway", "cbcf": "Cell broadcast",
        "hello-nf": "Example network function"},
    "Exposure and verticals": {
        "nef": "Network exposure", "capif": "API gateway for partners", "akma-af": "AKMA application",
        "ees": "Edge enabler server", "ecs": "Edge configuration server", "adaes": "Application analytics", "seal": "Vertical applications",
        "uae": "Drones", "vae": "Vehicles", "ddnmf": "Nearby discovery",
        "aiotf": "Ambient IoT function", "adm": "Ambient IoT device keys"},
    "Voice and messages": {
        "pcscf": "Proxy call control", "icscf": "Interrogating call control", "scscf": "Serving call control",
        "hss": "Voice subscribers", "imsas": "Voice application server", "imsgwf": "Voice charging gateway",
        "dcsf": "Data channel signalling", "mf": "Data channels of calls", "smsrouter": "SMS router", "ipsmgw": "SMS in the IMS", "smsf": "SMS over NAS", "smsc": "SMS centre", "mmsc": "Multimedia messages"},
    "Wi-Fi and fixed access": {
        "n3iwf": "Untrusted Wi-Fi", "tngf": "Trusted Wi-Fi", "nswof": "Wi-Fi offload"},
    "Charging and business": {
        "chf": "Charging", "product-catalog": "Products and prices", "balance-management": "Balances",
        "subscriber-management": "Customers", "roaming-interconnect": "Roaming agreements",
        "provisioning": "Orders and activation"},
    "Analytics and data": {
        "nwdaf": "Network analytics", "dccf": "Data collection", "mfaf": "Data messaging", "adrf": "Data and model store"},
    "Management": {
        "oam-gui-bff": "This console", "oam-pm": "Performance measurements", "nsms": "Slice management",
        "nssms": "Slice subnet management", "mcp-server": "Assistant access", "node-config": "Settings of all nodes"},
    "Lawful interception": {
        "li-admf": "Administration", "li-mdf": "Mediation and delivery 2", "li-mdf3": "Mediation and delivery 3"},
}


def specified(name: str) -> dict:
    """The full name and the specifications of a function. None is from memory: each is in hand."""
    lines = (HERE / "function-names.txt").read_text().splitlines()
    rest = dict(line.split(" = ", 1) for line in lines if " = " in line and line[0] != "#").get(name)
    if rest is None:
        raise SystemExit(f"{name}: give its full name in function-names.txt")
    full, _, specs = rest.partition(" | ")
    root = HERE.parents[1]
    in_hand = (root / "specs/3gpp/MANIFEST.tsv").read_text() + " ".join(p.name for p in (root / "specs/5G_APIs-REL-19").glob("TS*.yaml"))
    for spec in specs.split(", "):
        number = re.fullmatch(r"TS (\d\d)\.(\d{3})", spec)
        if not number or f"{number[1]}.{number[2]}" in in_hand or f"TS{number[1]}{number[2]}_" in in_hand:
            continue
        if not any(spec in p.read_text(errors="replace") for p in (root / "nfs" / name).rglob("*.cpp")):
            raise SystemExit(f"{name}: {spec} is neither in specs/ nor in its sources")
    return {"x-name": full, "x-spec": "" if specs == "own" else specs}


def described(name: str) -> dict:
    for group, nodes in NODES.items():
        if name in nodes:
            return {"description": nodes[name], "x-group": group, **specified(name)}
    raise SystemExit(f"{name}: give it a name in NODES of {Path(__file__).name}")


def explain(nf: str, props: dict) -> None:
    """The operator sees what each setting does; a new one without a word about it does not get in."""
    texts = dict(line.split(" = ", 1) for line in HELP.read_text().splitlines() if " = " in line and line[0] != "#")
    for key, prop in props.items():
        if prop.get("title") or prop.get("description"):
            continue
        text = texts.get(f"{nf}/{key}") or texts.get(key)
        if not text:
            raise SystemExit(f"{nf}: the setting {key} has no explanation: add one to {HELP.name}")
        prop["title"] = text


def apply_overlay(repo: Path, nf: str, props: dict, review: list[str]) -> None:
    """Reviewed replacements (overlay-nf-config.json): {nf: {"key[].sub": "<yaml file>#<pointer>"}}, or, for
    a setting of our own that no YAML describes, {"schema": {...}, "source": "<the code that parses
    it>"}. Each replaces a subtree the deriver could only guess from the current file values."""
    if not OVERLAY.is_file():
        return
    overlay = json.loads(OVERLAY.read_text())
    shared = {path: ref for path, ref in overlay.get("*", {}).items() if path in props}  # every NF that has it
    for path, ref in {**shared, **overlay.get(nf, {})}.items():
        *parents, leaf = path.split(".")
        container = {"properties": props}
        for part in parents:
            if part.endswith("[]"):
                container = container["properties"][part[:-2]]["items"]
            else:
                container = container["properties"][part]
        if leaf not in container["properties"]:
            raise SystemExit(f"overlay {nf}: {path} does not exist in config/{nf}.json")
        if isinstance(ref, dict):
            if not (repo / ref["source"]).is_file():
                raise SystemExit(f"overlay {nf}: {path} names a missing source {ref['source']}")
            resolved = {**resolve_inline(repo, ref["schema"]), "x-parsed-by": ref["source"]}
        else:
            resolved = resolve_yaml_ref(repo / "specs" / "5G_APIs-REL-19", ref)
            resolved["x-yaml"] = ref
        container["properties"][leaf] = resolved
        review[:] = [r for r in review if not r.startswith(path)]


def without_fields(schema: dict, path: str) -> list[str]:
    """Settings that the console could only show as raw text: a list of unknown items, a group of
    unknown members, a value of unknown type. A 3GPP type is taken as its YAML has it."""
    if "x-yaml" in schema or "enum" in schema or "const" in schema:
        return []
    choices = [c for word in ("oneOf", "anyOf", "allOf") for c in schema.get(word, [])]
    if choices:
        return [found for c in choices for found in without_fields({"type": schema.get("type"), **c}, path)
                if "properties" in c or "items" in c or "type" in c]
    kind = schema.get("type")
    if kind == "array":
        return without_fields(schema["items"], path + "[]") if schema.get("items") else [path]
    if kind == "object":
        more = schema.get("additionalProperties")
        members = schema.get("properties", {})
        found = [f for k, v in members.items() for f in without_fields(v, f"{path}.{k}")]
        if isinstance(more, dict):
            found += without_fields(more, path + ".*")
        elif not members:
            found.append(path)
        return found
    return [] if kind else [path]


def derive_one(repo: Path, cfg: Path) -> tuple[dict, dict]:
    name = cfg.stem
    doc = json.loads(cfg.read_text())
    required, optional, read, files = scan(repo, name)
    review: list[str] = []
    props = {}
    for key, value in doc.items():
        s = value_schema(value, key, review)
        typed = required.get(key) or optional.get(key)
        if typed:
            if typed["env"]:
                s["x-env-override"] = typed["env"]
            s["x-cpp-type"] = typed["cpp"]
        if is_credential(key, value):
            s["x-sensitivity"] = "credential"
        locked = LOCKED | LOCKED_OF.get(name, {})
        if key in locked:
            s["x-locked"] = locked[key]
        if key not in read:
            review.append(f"{key}: present in the file but no source line visibly reads it")
        props[key] = s
    apply_overlay(repo, name, props, review)
    if raw := [f for key, prop in props.items() for f in without_fields(prop, key)]:
        raise SystemExit(f"config/{name}.json: no fields on the operator's screens for {', '.join(raw)}: "
                         f"describe them in {OVERLAY.name}")
    explain(name, props)
    missing = sorted(k for k in required if k not in doc)
    for k in missing:
        review.append(f"{k}: read with require<> but absent from the file (env-only?)")
    schema = {
        "$schema": "http://json-schema.org/draft-07/schema#",
        "$comment": ("GENERATED by gui/schema-gen/derive_nf_config_schemas.py from "
                     f"config/{name}.json + its source (ADR-0425). Do not edit; regenerate."),
        "title": name,
        **described(name),
        "type": "object",
        "additionalProperties": False,
        "properties": props,
        "required": sorted(k for k in required if k in doc),
        "x-config-file": f"config/{name}.json",
        "x-source": sorted({str(d.relative_to(repo)) for d in source_dirs(repo, name)}),
        "x-apply": "restart",  # no component re-reads its config file at runtime (ADR-0425)
        "x-review": review,
    }
    info = {"name": name, "keys": len(doc), "required": len(schema["required"]),
            "credentials": sum(1 for p in props.values() if p.get("x-sensitivity")),
            "review": len(review), "sources": schema["x-source"], "files": len(files)}
    return schema, info


def main(argv: list[str]) -> int:
    if len(argv) < 3:
        print(__doc__)
        return 2
    repo, out = Path(argv[1]), Path(argv[2])
    mode = argv[3] if len(argv) > 3 else ""
    results = [derive_one(repo, c) for c in sorted((repo / "config").glob("*.json"))]
    if mode == "--matrix":
        bff = json.loads((repo / "config" / "oam-gui-bff.json").read_text())
        editable = set(bff.get("nf_config", {}).get("editable", []))
        print("| Component | Config source | Schema derived | Keys / required / credentials | "
              "Review items | Apply | GUI (static config) | Data managed via API (c) |")
        print("|---|---|---|---|---|---|---|---|")
        for schema, i in results:
            gui = "view + four-eyes edit + rollback" if i["name"] in editable else "view only"
            print(f"| {i['name']} | config/{i['name']}.json + {', '.join(i['sources']) or '(no source dir)'} "
                  f"| yes | {i['keys']} / {i['required']} / {i['credentials']} | {i['review']} | "
                  f"{schema['x-apply']} (no live reload) | {gui} | "
                  f"{DATA_SURFACES.get(i['name'], 'not assessed')} |")
        return 0
    stale = []
    for schema, info in results:
        rendered = json.dumps(schema, indent=2) + "\n"
        target = out / f"{info['name']}.schema.json"
        if mode == "--check":
            if not target.exists() or target.read_text() != rendered:
                stale.append(str(target))
        else:
            out.mkdir(parents=True, exist_ok=True)
            target.write_text(rendered)
    if mode == "--check":
        extra = sorted({p.name for p in out.glob("*.schema.json")} -
                       {f"{i['name']}.schema.json" for _, i in results})
        if stale or extra:
            print("stale NF config schemas (regenerate):", *stale, *extra, sep="\n  ", file=sys.stderr)
            return 1
        print(f"{len(results)} NF config schemas up to date")
        return 0
    print(f"wrote {len(results)} schemas to {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
