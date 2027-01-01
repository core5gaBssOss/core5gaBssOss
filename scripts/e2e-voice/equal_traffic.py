#!/usr/bin/env python3
"""ADR-0969: a run in which every test case has the same number of customers and of CDR rows. equal_plan.py makes the plan,
product_round.py has the cases and sends what a customer does.

    run     order the customers, then send every visit: round after round, one visit of each customer who has one left
    check   the CDRs of every case, the charge of every customer and what is left on every balance
    bills   the bill of postpaid customers, --bills of each case and segment, against what they used

Half of the customers of each case are prepaid and half are postpaid, of both segments, except in the shared cases and those
with a limit: there all pay from a balance. A postpaid customer's balance must stay untouched.

A stopped run goes on with the same command: the state file has the rounds that are finished. The round that was cut is sent
again in full, so its CDRs are more than planned, and `check` says so.
A customer whose request gets no answer, or a 5xx, over HTTP, or no units over Diameter or CAP, is set aside: no more visits, and no number of CDRs to compare.
What the CDRs say was charged must still be what left the balance. `run` ends when more than --most-failed of the requests failed.
A wrong answer ends the run at once, and so does a broken Diameter or CAP connection, which many customers share.

    equal_traffic.py run --total 2000000 --customers 100000 --first-imsi 999700800000001 --first-msisdn 99970800000001 \\
        --state state.json [--rate 300]
    equal_traffic.py check --state state.json --cdrs cdrs.tsv --balances balances.tsv
    equal_traffic.py bills --state state.json --period-start S --period-end S [--bills 1]
cdrs.tsv: subscriber_identifier, rows, rows of operation Release or Event, sum of their reserved_cost, by subscriber.
balances.tsv: id, remaining_value_amount, reserved_value_amount of balance_mgmt.bucket."""
import argparse
import collections
import json
import math
import os
import sys
import time

import equal_plan as ep
import product_round as pr


def customers_of(cells, first_imsi):
    """One dictionary for each customer: case, segment, visits, how many of these report once more, what they cost."""
    out = []
    for cell in cells:
        eur = pr.CASES[cell["case"]][3] * pr.FACTOR[cell["segment"]]
        shared = cell["case"] in pr.SHARED_CASES
        for k, visits in enumerate(ep.shares(cell["visits"], cell["customers"])):
            supi = "imsi-%015d" % (first_imsi + len(out))
            limited = cell["case"] in pr.LIMIT_CASES
            name = "family" if cell["segment"] == pr.CONSUMER else "department"
            out.append({"supi": supi, "case": cell["case"], "segment": cell["segment"], "visits": visits, "more": 0, "eur": eur,
                        "shared": shared, "prepaid": shared or limited or k % 2 == 0,
                        "bucket": ("limited-" + supi if limited else
                                   "equal-%s-%015d-%d" % (name + pr.SHARED_CASES[cell["case"]], first_imsi, k) if shared else supi),
                        "once": pr.PASSES.get(pr.CASES[cell["case"]][1], (0, 0.0))[1] * pr.FACTOR[cell["segment"]],
                        "limited": limited, "start": math.ceil(visits * eur) + 100})
            if limited:  # what the balance of the company has
                out[-1]["start"] = pr.limits_of(cell["case"], cell["segment"], visits)["company"]
        for n in range(cell["more"]):  # the visits that report once more, one after the other to the customers
            out[len(out) - cell["customers"] + n % cell["customers"]]["more"] += 1
    return out


def uses_of(customers, number):
    """What happens in round `number`, from 0: [(supi, act, more)]."""
    out = []
    for c in customers:
        if number < c["visits"]:
            out.append((c["supi"], pr.CASES[c["case"]][2], int(number < c["more"])))
    return out


def save(path, state):
    with open(path + ".new", "w") as f:
        json.dump(state, f)
    os.replace(path + ".new", path)


def balances_sql(customers):
    buckets = collections.defaultdict(list)
    for c in customers:
        if c["shared"]:
            buckets[c["bucket"]].append(c)
    print("BEGIN;")
    for c in customers:
        if c["limited"]:
            print("\n".join(pr.limits_sql(c, c["visits"])))
    for bucket, members in buckets.items():
        print(pr.balance_sql(bucket, sum(c["start"] for c in members)))
        for n, c in enumerate(members):
            print(pr.sb.PARTY_SQL % {"bucket": bucket, "supi": c["supi"], "n": n})
    print("COMMIT;")


def planned(args):
    cells, wrong = ep.plan(args.total, args.customers)
    for case, segment, why in wrong:
        print("CANNOT %s, %s: %s" % (case, segment.lower(), why), file=sys.stderr)
    if wrong:
        raise SystemExit(1)
    return customers_of(cells, args.first_imsi)


def cmd_shared(args):
    balances_sql(planned(args))
    return 0


def cmd_run(args):
    if os.path.exists(args.state):
        with open(args.state) as f:
            state = json.load(f)
    else:
        customers = planned(args)
        ids, began = pr.make_offerings(), time.time()
        pr.order(customers, ids, args.first_msisdn)
        pr.buy(customers, ids)
        state = {"customers": customers, "rounds": 0, "requests": 0, "cut": False, "month": pr.now()[:7]}
        save(args.state, state)
        print("%d customers in %d s" % (len(customers), time.time() - began), flush=True)
        time.sleep(args.wait)
    pr.rs.token()  # registers this client at the NRF
    rounds = max(c["visits"] for c in state["customers"])
    began, sent = time.time(), 0
    while state["rounds"] < rounds:
        failed = state.setdefault("failed", [])
        aside = set(failed)
        uses = [use for use in uses_of(state["customers"], state["rounds"]) if use[0] not in aside]
        again, state["cut"] = state["cut"], True
        if again:
            state["repeated"] = state.get("repeated", []) + [state["rounds"]]
        save(args.state, state)
        for start in range(0, len(uses), args.together):
            n = pr.charge(uses[start:start + args.together], str(state["rounds"]), say=lambda _: None, failed=failed)
            sent, state["requests"] = sent + n, state["requests"] + n
            if len(failed) > max(20, args.most_failed * state["requests"]):
                save(args.state, state)
                raise SystemExit("%d of %d requests failed" % (len(failed), state["requests"]))
            if args.rate:
                time.sleep(max(0.0, sent / args.rate - (time.time() - began)))
        state["rounds"], state["cut"] = state["rounds"] + 1, False
        save(args.state, state)
        print("%s round %d of %d: %d requests, %d failed, %.0f a second" % (pr.now(), state["rounds"], rounds, state["requests"], len(failed),
                                                             sent / (time.time() - began)), flush=True)
    if state.get("month") == pr.now()[:7]:
        pr.check_speeds([(c["supi"], c["visits"] * c["eur"]) for c in state["customers"]
                         if c["supi"] not in state["failed"] and pr.CASES[c["case"]][1] == pr.SPEED])
    else:
        print("speeds not checked: the month has changed, so what was spent counts from zero")
    return 0


def check(customers, cdrs, balances, failed=()):
    """[(case, segment, customers, rows planned, rows, charges wrong)], the wrong balances. Names no customer."""
    aside = set(failed)
    cells = collections.OrderedDict()
    spent, start, shared = collections.Counter(), collections.Counter(), set()
    for c in customers:
        offering, act = pr.CASES[c["case"]][1:3]
        cell = cells.setdefault((c["case"], c["segment"]), [0, 0, 0, 0])
        rows, finals, cost = cdrs.get(c["supi"], (0, 0, 0.0))
        cell[0] += 1
        if c["supi"] in aside:
            cell[3] += cost > c["visits"] * c["eur"] + pr.TOLERANCE * c["visits"]
        else:
            cell[1] += c["visits"] * ep.rows_of_visit(offering, act) + c["more"]
            cell[2] += rows
            cell[3] += finals != c["visits"] or abs(cost - c["visits"] * c["eur"]) > pr.TOLERANCE * c["visits"]
        if c["prepaid"]:
            spent[c["bucket"]] += (cost if c["supi"] in aside else c["visits"] * c["eur"]) + c.get("once", 0.0)
            start[c["bucket"]] += c["start"]
            shared |= {c["bucket"]} if c["shared"] else set()
    wrong = sum(any(abs(v) > pr.TOLERANCE for v in balances.get(c["bucket"], (0.0, 0.0))) for c in customers if not c["prepaid"])
    for bucket, amount in spent.items():
        left, held = balances.get(bucket, (-1.0, 0.0))
        wrong += abs(left - (start[bucket] - amount)) > 1e-3 or abs(held) > pr.TOLERANCE
    return [(*key, *cell) for key, cell in cells.items()], wrong


def cmd_check(args):
    with open(args.state) as f:
        state = json.load(f)
    with open(args.cdrs) as f:
        cdrs = {s: (int(n), int(m), float(eur)) for s, n, m, eur in (line.rstrip("\n").split("\t") for line in f)}
    with open(args.balances) as f:
        balances = {b: (float(left), float(held or 0)) for b, left, held in (line.rstrip("\n").split("\t") for line in f)}
    cells, balances_wrong = check(state["customers"], cdrs, balances, state.get("failed", ()))
    bad = 0
    for number, segment, people, plan, rows, charges in cells:
        good = rows == plan and not charges
        bad += not good
        print("%-5s %3d %s | %s, %s: %d customers, %d of %d CDRs, %d wrong"
              % ("ok" if good else "WRONG", number + 1, pr.CASES[number][1], pr.CASES[number][0], segment.lower(), people, rows,
                 plan, charges))
    if state.get("repeated"):
        print("rounds sent again after a stop: %s" % ", ".join(str(n + 1) for n in state["repeated"]))
    if state.get("failed"):
        print("%d customers set aside after a failed request, %.4f %% of the requests"
              % (len(state["failed"]), 100 * len(state["failed"]) / state["requests"]))
    print("%d cases and segments, %d customers, %d of %d CDRs; %d cases wrong, %d balances wrong"
          % (len(cells), len(state["customers"]), sum(c[4] for c in cells), sum(c[3] for c in cells), bad, balances_wrong))
    for segment in pr.SEGMENTS:
        for name, prepaid in (("prepaid", True), ("postpaid", False)):
            kind = [c for c in state["customers"] if c["segment"] == segment and c["prepaid"] == prepaid]
            print("%s, %s: %d customers, %d cases wrong, %d balances wrong" % (
                (segment.lower(), name, len(kind)) + wrong_of(check(kind, cdrs, balances, state.get("failed", ())))))
    return 1 if bad or balances_wrong else 0


def wrong_of(result):
    cells, balances_wrong = result
    return sum(c[4] != c[3] or c[5] > 0 for c in cells), balances_wrong


def billed(customers, count, failed=()):
    """{account: (EUR, number of lines)} and who it is, for the first postpaid customers of each case and segment."""
    aside, seen, want, who = set(failed), collections.Counter(), {}, {}
    for c in customers:
        key = c["case"], c["segment"]
        if c["prepaid"] or c["supi"] in aside or not c["eur"] or seen[key] >= count:
            continue
        seen[key] += 1
        account = "acc-" + c["supi"]
        want[account] = c["visits"] * c["eur"] + c["once"], c["visits"] + (c["once"] > 0)
        who[account] = {"subscriberIdentifier": c["supi"]}
    return want, who


def cmd_bills(args):
    with open(args.state) as f:
        state = json.load(f)
    want, who = billed(state["customers"], args.bills, state.get("failed", ()))
    return 1 if pr.compare_bills(pr.billing_api(args, who), want) or not want else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0], formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(required=True)
    for name, command in (("shared-balances", cmd_shared), ("run", cmd_run)):
        c = commands.add_parser(name)
        c.set_defaults(run=command)
        c.add_argument("--total", type=int, required=True)
        c.add_argument("--customers", type=int, default=100000)
        c.add_argument("--first-imsi", type=int, required=True)
        if name == "run":
            c.add_argument("--first-msisdn", type=int, required=True)
            c.add_argument("--state", required=True)
            c.add_argument("--rate", type=float, default=0, help="CDRs a second at most; 0: as fast as it goes")
            c.add_argument("--together", type=int, default=2000, help="customers who are active at the same time")
            c.add_argument("--most-failed", type=float, default=0.001, help="share of the requests, from 20 failures on")
            c.add_argument("--wait", type=float, default=35, help="seconds for the CHF to read the catalogue")
    c = commands.add_parser("check")
    c.set_defaults(run=cmd_check)
    for name in ("--state", "--cdrs", "--balances"):
        c.add_argument(name, required=True)
    c = commands.add_parser("bills")
    c.set_defaults(run=cmd_bills)
    for name in ("--state", "--period-start", "--period-end"):
        c.add_argument(name, required=True)
    c.add_argument("--bills", type=int, default=1, help="postpaid customers of each case and segment")
    args = parser.parse_args()
    return args.run(args)


if __name__ == "__main__":
    sys.exit(main())
