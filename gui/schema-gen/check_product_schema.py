#!/usr/bin/env python3
"""Every rule that the charging function reads from a price, and every member of a purse, has a field on the operator's
screens (ADR-1043), and the screens offer nothing that the services do not read.

  check_product_schema.py <repo_root>
"""
import json
import re
import sys
from pathlib import Path

# A name of the CHF -> the names of the form, where they differ.
IN_THE_FORM = {"ratingGroup": {"services"}, "chargingScope": {"when"}}
# Members of the price itself, not of its characteristics.
OF_THE_PRICE = {"name", "amount", "unit", "price"}


def main():
    repo = Path(sys.argv[1])
    schemas = repo / "gui/web/src/schemas"
    problems = []

    read = set()
    for file in sorted((repo / "nfs/chf/src").glob("*.cpp")):
        source = file.read_text()
        read |= set(re.findall(r'find_characteristic_value\([^;"]*"(\w+)"', source))
        if "find_characteristic_value(price.prodSpecCharValueUse, name)" in source:  # the conditions, in a loop
            loop = source[:source.index("find_characteristic_value(price.prodSpecCharValueUse, name)")]
            read |= set(re.findall(r'"(\w+)"', loop[loop.rindex("for ("):]))
    if not {"included", "chargedIf", "refuseIf"} <= read:
        problems.append(f"the rules of the CHF were not found: {sorted(read)}")
    wanted = OF_THE_PRICE.union(*(IN_THE_FORM.get(name, {name}) for name in read))
    price = json.loads((schemas / "product.schema.json").read_text())["properties"]["prices"]["items"]["properties"]
    problems += [f"the CHF reads {name}, and the product form has no field for it" for name in sorted(wanted - set(price))]
    problems += [f"the product form has {name}, which the CHF does not read" for name in sorted(set(price) - wanted)]

    tests = set(price["when"]["items"]["properties"]["test"]["enum"])
    source = (repo / "gui/bff/src/products.cpp").read_text()
    problems += [f"the test {name} has no translation in products.cpp" for name in sorted(tests) if f'"{name}"' not in source]
    known = set(re.findall(r'name == "(\w+)"', (repo / "nfs/chf/src/charging_condition.cpp").read_text()))
    problems += [f"the CHF knows the test {name}, and products.cpp does not" for name in sorted(known) if f'"{name}"' not in source]

    known = re.search(r"kKnown\{([^}]*)\}", (repo / "bss/balance-management/src/purse.cpp").read_text())
    purse = set(re.findall(r'"(\w+)"', known.group(1)))
    shown = set(json.loads((schemas / "provisioning-purse.schema.json").read_text())["properties"])
    problems += [f"a purse has {name} on one side only (service, form)" for name in sorted(purse ^ shown)]

    if problems:
        sys.exit("\n".join("FAIL: " + one for one in problems))
    print(f"every rule has a field: {len(read)} of the CHF, {len(tests)} tests, {len(purse)} members of a purse")


if __name__ == "__main__":
    main()
