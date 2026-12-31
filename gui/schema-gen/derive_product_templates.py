#!/usr/bin/env python3
"""Ready products for the operator's product screen (ADR-1043).

  derive_product_templates.py <repo_root> <out.json> [--check]

Everything comes from the scripts that test the same products on the real CHF, so a template is what is tested: the products of
the README (product_round.py), the 53 ideas (idea_products.py) and the 55 packages (packages.py). A role in "@..." is a balance
that the operator fills in.
"""
import json
import re
import sys
from pathlib import Path

CONDITIONS = ("chargedWhile", "chargedIf", "refuseIf")


class Opened(Exception):
    pass


class Purse:
    """Stands for the play of an idea, up to the opening of its purse."""

    def open(self, amount, members, **more):
        self.found = (amount, members, more)
        raise Opened

    def __getattr__(self, _):
        return lambda *a, **k: 0.0


def condition(required):
    if isinstance(required, dict):
        if set(required) == {"min"}:
            return {"test": "atLeast", "value": required["min"]}
        if set(required) == {"max"}:
            return {"test": "atMost", "value": required["max"]}
        if set(required) == {"min", "max"}:
            return {"test": "between", "value": [required["min"], required["max"]]}
    if isinstance(required, list):  # the form drops an empty value; the CHF takes both forms for "not known"
        required = [{"exists": False} if one is None else one for one in required]
    return {"test": "is", "value": required}


def price(item, factor=1.0):
    groups = item["rating_group"]
    out = {"name": item["name"], "services": groups if isinstance(groups, list) else [groups], "amount": item["per"][0],
           "unit": item["per"][1].upper(), "price": round(item["eur"] * factor, 6)}
    if item.get("scope"):
        out["when"] = [{"parameter": k, **condition(v)} for k, v in item["scope"].items()]
    if item.get("pooling"):
        out["unitPooling"] = item["pooling"]
    if item.get("at_once", 1) != 1:
        out["unitsPerGrant"] = item["at_once"]
    if item.get("share") is not None:
        out["personSharePercent"] = item["share"]
    for rule, value in item.get("rules", {}).items():
        if rule in CONDITIONS:
            test = "isNot" if "isNot" in value else "is"
            rest = {k: v for k, v in value.items() if k not in ("is", "isNot")}
            value = {**rest, "test": test, "value": value[test]}
        out[rule] = value
    return out


def main():
    repo, target = Path(sys.argv[1]), Path(sys.argv[2])
    sys.path.insert(0, str(repo / "scripts/e2e-voice"))
    import idea_products as ideas
    import packages
    import product_round as rounds

    out = []
    for name, prices in rounds.OFFERINGS.items():
        product = {"name": name, "prices": [price(one) for one in prices]}
        if name in rounds.PASSES:
            days, eur = rounds.PASSES[name]
            product["term"] = {"amount": days, "unit": "day", "price": eur}
        if name in rounds.PROFILES:
            product["speedProfile"] = rounds.PROFILES[name]
        out.append({"group": "Standard products", "name": name[0].upper() + name[1:], "product": product})

    said = {}
    for number, name, idea in re.findall(r"^\| (\d+) \| \*\*([^*]+)\*\* \| ([^|]+) \|", (repo / "docs/PRODUCT_IDEAS.md").read_text(), re.M):
        said[name] = (int(number), idea.strip())
    for name, people, script in ideas.IDEAS:
        number, idea = said[name]
        entry = {"group": "Innovative products", "number": number, "name": name, "idea": idea}
        products = sorted(set(people.values()) - {"general"})
        play = Purse()
        try:
            script(play)
        except Opened:
            amount, members, more = play.found
            owners = more.pop("owners", ["owner"])
            entry["purse"] = {"amount": amount, "members": ["@" + m for m in members],
                              **({"owner": "@" + owners[0]} if len(owners) == 1 else {"owners": ["@" + o for o in owners]}),
                              **{k: ["@" + v for v in value] if isinstance(value, list) else value if value in ("owners", "members") else "@" + value
                                 for k, value in more.items() if k != "until"}}
        except (TypeError, AttributeError, KeyError, ValueError):
            pass  # it opens no purse
        for one in products or ([] if "purse" in entry else ["general"]):
            product = {"name": name + (": " + one if len(products) > 1 else ""),
                       "prices": [price(item) for item in ideas.PRODUCTS[one]]}
            out.append({**entry, "product": product, **({"name": product["name"]} if len(products) > 1 else {})})
        if not products and "purse" in entry:
            out.append(entry)
    missing = set(said) - {one["name"].split(":")[0] for one in out}
    if missing:
        sys.exit(f"FAIL: no template for {sorted(missing)}")

    for number, package in enumerate(packages.PACKAGES, 1):
        prices = []
        for service in sorted(package["amounts"], key=lambda s: -len(packages.SERVICES[s]["scope"] or {})):
            what = packages.SERVICES[service]
            amount, unit = packages.PER[what["unit"]]
            one = price({"name": what["text"], "rating_group": what["groups"], "per": (amount, unit),
                         "eur": packages.BEYOND[service], "scope": what["scope"]})
            one["included"] = {"name": service, "amount": package["amounts"][service], "unit": what["unit"].upper(),
                               "then": "stop" if service in package["stop"] else "pay"}
            prices.append(one)
        entry = {"group": "Packages", "number": number, "name": package["name"], "idea": package["idea"], "product": {
            "name": package["name"], "segment": package["segment"].lower(),
            "term": {"amount": 30, "unit": "day", "price": package["eur"]}, "prices": prices}}
        if package["members"]:
            entry["members"] = package["members"]
        if package["limit"]:
            service, amount = package["limit"]
            entry["memberLimits"] = {service: {"amount": amount, "unit": packages.SERVICES[service]["unit"].upper()}}
        out.append(entry)

    # The functions that carry or charge the service: the console shows the products on their pages (ADR-1066).
    services = [{"ratingGroup": number, "title": title, "functions": functions.split()} for title, number, functions in (
        ("Data", rounds.DATA, "smf upf pcf"), ("SMS", rounds.SMS, "smsf smsc"), ("MMS", rounds.MMS, "mmsc"),
        ("Edge requests", rounds.EDGE, "ees"), ("Nearby discovery", rounds.NEARBY, "ddnmf"),
        ("Quality on demand (API)", rounds.API, "nef pcf"), ("Calls (VoNR)", rounds.VONR, "pcscf icscf scscf imsas imsgwf"),
        ("Calls (VoLTE)", rounds.VOLTE, "chf"), ("Calls (2G, CAMEL)", rounds.CALL_2G, "chf"),
        ("Calls (3G, CAMEL)", rounds.CALL_3G, "chf"), ("Tags (Ambient IoT)", rounds.TAGS, "nef aiotf adm"),
        ("Drone information", rounds.DRONES, "nef uae"), ("Vehicle settings", rounds.VEHICLES, "nef pcf"),
        ("Network analytics", rounds.ANALYTICS, "nef nwdaf"), ("Location and partner events", rounds.PARTNERS, "nef udm amf"),
        ("Drone traffic", rounds.DRONE_TRAFFIC, "uae"), ("Vehicle messages", rounds.CONNECTED, "vae"))]
    head = json.dumps("Generated by gui/schema-gen/derive_product_templates.py (ADR-1043) from the scripts that test these products. Do not edit.")
    text = '{"$comment": ' + head + ',\n"services": [\n' + ",\n".join(json.dumps(s) for s in services) + '\n],\n"templates": [\n' + \
        ",\n".join(json.dumps(one, ensure_ascii=False, separators=(",", ":")) for one in out) + "\n]}\n"
    if "--check" in sys.argv:
        if not target.exists() or target.read_text() != text:
            sys.exit(f"FAIL: {target} is stale: run {Path(__file__).name} without --check")
    else:
        target.write_text(text)
    print(f"{len(out)} templates: " + ", ".join(f"{sum(o['group'] == g for o in out)} {g}" for g in dict.fromkeys(o["group"] for o in out)))


if __name__ == "__main__":
    main()
