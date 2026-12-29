#!/usr/bin/env python3
"""ADR-0969: the plan of a run in which every test case has the same number of customers and of CDR rows, for consumers and
for enterprise customers alike. Only the plan: product_round.py has the cases and sends what they charge.

    equal_plan.py --total 2000000 [--customers 100000]

Every customer uses their product at least once. A visit is one session, call or message; its rows are the CDRs the CHF
writes for it. Where the rows of a case are no multiple of a visit's, some visits report once more on the way."""
import argparse
import math
import sys

import product_round as pr


def shares(total, parts):
    """total in whole parts that differ by one at most."""
    base, more = divmod(total, parts)
    return [base + (n < more) for n in range(parts)]


def fits(scope, protocol, information):
    for name, wanted in (scope or {}).items():
        have = protocol if name == "protocol" else information.get(name)
        if have not in (wanted if isinstance(wanted, list) else [wanted]):
            return False
    return True


def grant(offering, act):
    """What the CHF grants a Diameter or CAP client at once: the amount of the first price that fits, data up to its limit."""
    kind, rating_group, use = act
    context, extra = (use[0], use[5]) if kind == "diameter" else ("", b"")
    protocol = "CAP" if kind == "cap" else "Ro" if context.startswith("32260") else "Gy"
    apn = pr.avps(extra).get(30, b"").decode() if extra else ""
    for price in pr.OFFERINGS[offering]:
        groups = price["rating_group"] if isinstance(price["rating_group"], list) else [price["rating_group"]]
        if rating_group in groups and fits(price.get("scope"), protocol, {"Gy.Called-Station-Id": apn}):
            number, unit = price["per"]
            size = number * {"GB": pr.GB, "MB": pr.MB, "MIN": pr.MINUTE, "HOUR": pr.HOUR}[unit]
            return min(size, pr.GRANT) if unit in ("GB", "MB") else size * price["at_once"]
    raise ValueError("no price of %s fits" % offering)


def rows_of_visit(offering, act):
    if act[0] == "event":
        return 1
    if act[0] == "session":
        return act[3]
    amount, report = act[2][3:5] if act[0] == "diameter" else (act[2], act[2])
    return 1 + math.ceil(amount / min(report, grant(offering, act)))


def cell(rows, customers, each):
    """One case and segment: (visits, how many of them report once more). ValueError when it cannot be done exactly."""
    visits, more = divmod(rows, each)
    if visits < customers:
        raise ValueError("%d rows give %d visits of %d rows for %d customers: it needs larger grants or fewer reports"
                         % (rows, visits, each, customers))
    if more > visits:
        raise ValueError("%d rows are left for %d visits" % (more, visits))
    return visits, more


def plan(total, customers):
    """[{case, offering, segment, customers, rows, each, visits, more}], and what cannot be done as [(case, segment, why)]."""
    cells = [(number, segment) for number in range(len(pr.CASES)) for segment in pr.SEGMENTS]
    rows = shares(total, len(cells))
    people = {segment: shares(customers // 2, len(pr.CASES)) for segment in pr.SEGMENTS}
    out, wrong = [], []
    for (number, segment), share in zip(cells, rows):
        case, offering, act, _ = pr.CASES[number]
        each, count = rows_of_visit(offering, act), people[segment][number]
        try:
            visits, more = cell(share, count, each)
        except ValueError as e:
            wrong.append((offering + " | " + case, segment, str(e)))
            continue
        out.append({"case": number, "offering": offering, "segment": segment, "customers": count, "rows": share, "each": each,
                    "visits": visits, "more": more})
    return out, wrong


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--total", type=int, required=True, help="CDR rows of the run")
    parser.add_argument("--customers", type=int, default=100000, help="half of them are enterprise customers")
    args = parser.parse_args()
    cells, wrong = plan(args.total, args.customers)
    for c in cells:
        print("%4d %-30s %-34s %-10s %4d customers %7d rows, %6d visits of %2d rows, %2d with one more"
              % (c["case"] + 1, c["offering"], pr.CASES[c["case"]][0], c["segment"].lower(), c["customers"], c["rows"],
                 c["visits"], c["each"], c["more"]))
    for case, segment, why in wrong:
        print("CANNOT %s, %s: %s" % (case, segment.lower(), why))
    print("%d cases, %d customers, %d rows" % (len({c["case"] for c in cells}), sum(c["customers"] for c in cells),
                                              sum(c["rows"] for c in cells)))
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
