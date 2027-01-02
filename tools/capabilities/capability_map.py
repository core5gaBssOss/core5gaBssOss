#!/usr/bin/env python3
"""The map of each function, its capabilities, its tables and its tests, from the code (ADR-1111).

  capability_map.py           writes docs/CAPABILITY_MAP.md
  capability_map.py --check   exit 1 if that file is not up to date

"Tests" are the test files that name both the function and the setting. That a test names a setting
does not show that it checks the effect; that none does shows a gap.
"""
import glob, json, os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
os.chdir(ROOT)
OUT = "docs/CAPABILITY_MAP.md"
COMMON = ("port sbi_bind_address advertised_ipv4 metrics_bind_address nrf_base_url advertised_fqdn managedNFProfile "
          "told_parameters scp_base_url sbi_alternatives self_base_url oauth2_required redis_url redis_mode redis_pool_size "
          "state_name max_tps tps_burst db_pool_size store_max_entries store_max_entries_per_consumer "
          "subscription_max_lifetime_seconds store_sweep_interval_seconds _comment").split()
SOURCES = {"oam-gui-bff": "gui/bff/src", "mcp-server": "tools/mcp-server", "oam-pm": "tools/oam-pm"}


def read(pattern):
    return {p: open(p, encoding="utf-8").read() for p in sorted(glob.glob(pattern, recursive=True)) if os.path.isfile(p)}


def source(nf):
    for d in (f"nfs/{nf}/src", f"bss/{nf}/src", SOURCES.get(nf, "")):
        if d and os.path.isdir(d):
            return d
    found = [d for d in glob.glob(f"**/{nf}", recursive=True) if os.path.isdir(d) and glob.glob(d + "/**/*.cpp", recursive=True)]
    return found[0] if found else None


def tables_below(mapping, name):
    """All the tables that hold the setting `name`."""
    root = next(iter(mapping.values()), {})
    member = root.get("members", {}).get(name)
    if member is None:
        return []
    out = []
    def walk(m):
        if isinstance(m, dict):
            if isinstance(m.get("table"), str):
                out.append(m["table"])
                walk(mapping.get(m["table"], {}).get("members"))
            else:
                for v in m.values():
                    walk(v)
    walk(member)
    return out or ["setting." + member.get("column", name)]


def main():
    mapping = json.load(open("bss/node-config/src/tables.json"))
    tests = read("tests/**/*.[ch]pp") | read("nfs/*/tests/*.cpp") | read("bss/*/tests/*.cpp") | read("gui/bff/tests/*.cpp") | read("scripts/test/*.py")
    planned = json.load(open("tools/capabilities/planned.json"))
    # Each word between quotation marks; also UDM_MAP_SERVER_PORT, which sets map_server_port.
    words = {p: set(re.findall(r"""["']([A-Za-z_][A-Za-z0-9_]*)(?=["'=])""", t)) for p, t in tests.items()}
    lower = {p: t.lower().replace("_", "-") for p, t in tests.items()}
    business = {}
    for one in read("bss/node-config/src/function_tables/*.json").values():
        one = json.loads(one)
        business[one["function"]] = one["tables"]
    body, rows, untested, stores, screens, forgetful = [], 0, 0, 0, 0, []
    names = sorted(os.path.basename(p)[:-12] for p in glob.glob("gui/web/src/schemas/nf-config/*.schema.json"))
    for nf in names:
        schema = json.load(open(f"gui/web/src/schemas/nf-config/{nf}.schema.json"))
        folder = source(nf)
        code = "".join(read(folder + "/**/*.[ch]pp").values()) if folder else ""
        word = re.compile(rf"(?<![a-z0-9]){re.escape(nf)}(?![a-z0-9])")
        own = [p for p in tests if f"/{nf}/tests/" in p or (nf in lower[p] and word.search(lower[p]))]
        prefix = nf.replace("-", "_").upper() + "_"
        body.append(f"\n## {schema['x-name']} (`{nf}`)\n")
        body.append(f"Specifications: {schema.get('x-spec') or 'ours'}. Tests that use it: {len(own)}.\n")
        apis = sorted(set(re.findall(r'"/([a-z][a-zA-Z0-9-]+/v\d+)[/"]', code)))
        if apis:
            body.append("Interfaces named in its code (its own and those it calls): " + ", ".join(f"`{a}`" for a in apis) + ".\n")
        kept = [f"Valkey `{s}`" for s in sorted(set(re.findall(r'\.map\(\s*"([^"]+)"', code)))]
        if any(k.endswith("database_url") for k in schema["properties"]):
            sql = re.sub(r"(?m)^\s*//.*$", "", code)
            names_of = set(re.findall(r'(?:INSERT INTO|UPDATE)\s+([a-z0-9_]+\.?[a-z0-9_]+)', sql))
            kept += [f"PostgreSQL `{t}`" for t in sorted(names_of)]
        if not kept and "redis_url" in schema["properties"]:
            kept = ["Valkey, under its own keys"]
        if not kept and any(k.endswith("database_url") for k in schema["properties"]):
            kept = ["PostgreSQL"]
        kept += [f"PostgreSQL `{nf.replace('-', '_')}.{t['name']}`" for t in business.get(nf, [])]
        kept = [k for k in kept if k != "PostgreSQL"] or kept
        stores += len(kept)
        if not kept:
            forgetful.append(nf)
        body.append("What it keeps while it runs: " + (", ".join(kept) or "**nothing that survives a restart**") + ".\n")
        body.append("| Capability | Setting | Tables | Tests |\n|---|---|---|---|")
        for key, prop in schema["properties"].items():
            if key in COMMON:
                continue
            rows += 1
            named = [os.path.basename(p) for p in own if key in words[p] or prefix + key.upper() in words[p]]
            untested += not named
            tabs = tables_below(mapping.get(nf, {}), key)
            shown = ", ".join(f"`{t}`" for t in tabs[:3]) + (f" and {len(tabs) - 3} more" if len(tabs) > 3 else "")
            title = (prop.get("title") or key).replace("|", "/")
            body.append(f"| {title} | `{key}` | {shown or '-'} | {', '.join(named[:2]) + (f' and {len(named) - 2} more' if len(named) > 2 else '') or '**none**'} |")
        for t in business.get(nf, []):  # ADR-1112
            named = [os.path.basename(p) for p in own if t["name"] in words[p] or f"{nf}/tables/{t['name']}" in tests[p]]
            rows += 1
            untested += not named
            screens += 1
            who = "operators edit it" if t["writer"] == "operator" else "the function writes it"
            body.append(f"| {t['title']} ({who}) | screen **Network data, {t['title']}** | `{nf.replace('-', '_')}.{t['name']}` |"
                        f" {', '.join(named) or '**none**'} |")
        for _, what, spec, table, test in (p for p in planned if p[0] == nf):
            body.append(f"| **MISSING:** {what} ({spec}) | to be made | {table} | to be made: {test} |")
    head = f"""# Map of functions, capabilities, tables and tests

Made by `tools/capabilities/capability_map.py` from the code; do not edit. What is missing is in
`tools/capabilities/planned.json`; a line leaves it when the capability is built and tested.

| | |
|---|---|
| Functions and business domains | {len(names)} |
| Capabilities with a setting or a business table | {rows} |
| Business tables, each with its own screen | {screens} |
| of them named in no test | {untested} |
| Stores that survive a restart | {stores} |
| Functions that keep nothing over a restart | {len(forgetful)}: {", ".join(forgetful)} |
| Capabilities known to be missing | {len(planned)} |

**Tests** are the test files that name both the function and the setting. This does not prove that the
effect is checked; "none" proves a gap. Settings that nearly all functions have (addresses, ports,
Valkey, limits) are left out here; the live settings test covers them in the functions it starts.
"""
    text = head + "\n".join(body) + "\n"
    if "--check" in sys.argv:
        if not os.path.exists(OUT) or open(OUT).read() != text:
            sys.exit(f"{OUT} is not up to date: run tools/capabilities/capability_map.py")
        return
    open(OUT, "w").write(text)
    print(len(names), "functions,", rows, "capabilities,", untested, "without a test,", stores, "stores,", len(planned), "missing")


main()
