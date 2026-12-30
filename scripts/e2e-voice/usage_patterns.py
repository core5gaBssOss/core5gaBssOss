#!/usr/bin/env python3
"""Patterns of use that one charge for each customer cannot show (ADR-1000), on the same CHF as product_round.py.

  usage_patterns.py shared-balances --first-imsi N        SQL for the balances that several people share
  usage_patterns.py run    --first-imsi N --first-msisdn N --state state.json [--each 10] [--seed N]
  usage_patterns.py resume --state state.json             after the CHF was killed and started again
  usage_patterns.py check  --state state.json --cdrs cdrs.tsv --balances balances.tsv

  day       one customer uses ten services in a day; one bill has all of them
  random    services, amounts and their order drawn at random, two sessions open at once; a model beside the CHF adds up
  twice     each request is sent two times with the same key, the second one with or after the first; charged once
  last cent a balance is used up exactly; the next request gets nothing; after a top-up the service goes on
  rush      ten people ask at the same moment for more than their shared balance has
  limit     ten people of a department ask at the same moment for more than its limit; the company has enough
  product   a customer changes the product; each request has the price of its time
  pause     a customer is suspended and gets nothing, then goes on
  asked     a partner asks about a person; the partner pays, and the person gets 40 percent of it (ADR-1001)
  crash     sessions are open when the CHF is killed (`resume` ends them); each is charged once and in full

`run` stops at an answer that is wrong. `check` compares every charge and every balance with what the pattern allows.
cdrs.tsv and balances.tsv are those of product_round.py. IMSIs: 9 x --each + 20 for each segment, from the first one up.
"""
import argparse
import collections
import json
import random
import subprocess
import sys
import time

import product_round as pr
import roaming_sessions as rs
import seed_bundles as sb

BALANCE = pr.os.environ.get("BALANCE_BASE", "https://127.0.0.1:7786") + "/tmf-api/prepayBalanceManagement/v4"
PEOPLE = 10  # around one shared balance
COMPANY, OTHER_PRODUCT = "smart company", "rescue team"
RUSH_FITS = {pr.CONSUMER: 4, pr.ENTERPRISE: 7}  # how many of the ten the balance or the limit pays for
CENTS = 5  # requests that the balance of `last cent` pays for
PATTERNS = ("day", "random", "twice", "last cent", "product", "pause", "crash", "partner", "asked")
ASK_ME = "ask-me money"
OFFERING = {"day": "all services", "last cent": "tracking of goods", "partner": ASK_ME, "asked": ASK_ME}
OFFERINGS = {**pr.OFFERINGS, ASK_ME: [pr.p("location request", pr.PARTNERS, 100, "unit", 5.0, share=40)]}
# The model of `random`: EUR of one unit in the package "smart company", written here a second time and not taken from OFFERINGS.
MODEL = {"data": (pr.DATA, 0.8 / 1000), "wifi": (pr.DATA, 0.2 / 1000), "drone": (pr.DRONE_TRAFFIC, 0.09),
         "vehicle": (pr.CONNECTED, 0.025), "tags": (pr.TAGS, 0.02), "calls": (pr.API, 0.01)}


def ask(requests, tls, bearer=None):
    """[(url, body, key or None)] at the same time -> [(HTTP status, Location, cause)] in the same order."""
    blocks = []
    for n, (url, body, key) in enumerate(requests):
        lines = ["url = " + sb.quoted(url), 'header = "content-type: application/json"', "data-binary = " + sb.quoted(json.dumps(body)),
                 'output = "/tmp/pattern-%d"' % n, 'write-out = "%d %%{http_code} %%header{location}\\n"' % n]
        lines += ["header = " + sb.quoted("authorization: Bearer " + bearer)] if bearer else []
        lines += ["header = " + sb.quoted("3gpp-Sbi-Request-Info: idempotency-key=" + key)] if key else []
        blocks.append("\n".join(lines + ["%s = %s" % (tls[k][2:], sb.quoted(tls[k + 1])) for k in (0, 2, 4)]))
    out = subprocess.run(["curl", "-sS", "--parallel", "--parallel-immediate", "--parallel-max", "40", "--max-time", "60", "-K", "-"],
                         input="\nnext\n".join(blocks), capture_output=True, text=True)
    answers = {}
    for line in out.stdout.splitlines():
        fields = line.split()
        cause = ""
        if fields[1][0] in "45":
            with open("/tmp/pattern-" + fields[0]) as f:
                text = f.read()
            cause = json.loads(text).get("cause", "") if text.startswith("{") else text
        answers[int(fields[0])] = (fields[1], "".join(fields[2:]), cause)
    if len(answers) != len(requests):
        raise SystemExit("%d of %d requests were answered: %s" % (len(answers), len(requests), out.stderr[:200]))
    return [answers[n] for n in range(len(requests))]


def chf(requests):
    return ask([(url if url.startswith("http") else rs.CHF + url, body, key) for url, body, key in requests], rs.tls(),
               pr.token("nchf-convergedcharging"))


def expect(what, answers, want, cause=None):
    for n, (status, _, why) in enumerate(answers):
        if status != want or (cause and why != cause):
            raise SystemExit("WRONG %s, request %d: HTTP %s %s, expected %s %s" % (what, n + 1, status, why, want, cause or ""))


def event(supi, act):
    return (rs.SESSIONS, act[2](supi, 1), None)


def customers_of(first_imsi, each):
    """Each has: supi, pattern, segment, offering, bucket, prepaid, start (EUR), and `charges`, filled in while it runs."""
    out = []

    def add(pattern, segment, offering, start, bucket=None, **more):
        supi = "imsi-%015d" % (first_imsi + len(out))
        out.append({"supi": supi, "pattern": pattern, "segment": segment, "offering": offering, "start": start, "charges": [],
                    "bucket": bucket or supi, "prepaid": segment == pr.CONSUMER or pattern == "last cent" or bool(bucket), **more})
    for segment in pr.SEGMENTS:
        factor = pr.FACTOR[segment]
        for pattern in PATTERNS:
            for _ in range(each):
                add(pattern, segment, OFFERING.get(pattern, COMPANY), CENTS * 0.05 * factor if pattern == "last cent" else pr.START)
        for pattern in ("rush", "limit"):
            has = RUSH_FITS[segment] * 0.9 * factor
            for _ in range(PEOPLE):
                add(pattern, segment, COMPANY, has if pattern == "rush" else pr.START,
                    "%s-%015d-%s" % (pattern, first_imsi, segment.lower()), limit=has if pattern == "limit" else None)
    return out


def cmd_shared(args):
    groups = collections.defaultdict(list)
    for c in customers_of(args.first_imsi, args.each):
        if c["bucket"] != c["supi"]:
            groups[c["bucket"]].append(c)
    print("BEGIN;")
    limit = ("INSERT INTO balance_mgmt.spending_limit(bucket_id,party_id,parent_id,amount,period) "
             "VALUES('%s','%s',%s,%.6f,'none') ON CONFLICT (bucket_id,party_id) DO NOTHING;")
    for bucket, members in groups.items():
        print(pr.balance_sql(bucket, members[0]["start"]))
        for n, c in enumerate(members):
            print(sb.PARTY_SQL % {"bucket": bucket, "supi": c["supi"], "n": n})
        if members[0]["limit"]:
            print(limit % (bucket, "sales", "NULL", members[0]["limit"]))
            for c in members:
                print(limit % (bucket, c["supi"], "'sales'", pr.START))
    print("COMMIT;")
    return 0


def order(customers, ids, first_msisdn):
    pr.post_many({c["supi"]: (sb.ORDERS, {
        "idempotencyKey": "pattern-" + c["supi"], "supi": c["supi"], "msisdn": str(first_msisdn + i), "segment": c["segment"],
        "chargingMode": "PREPAID" if c["prepaid"] else "POSTPAID", "productOfferingId": ids[c["offering"], c["segment"]],
        "individual": {"givenName": "Pattern", "familyName": "Customer %d" % i},
        "initialBalance": {"usageType": "monetary", "unit": "EUR", "amount": c["start"] if c["prepaid"] else 0},
        "sim": {"k": "0" * 32, "opc": "1" * 32}}) for i, c in enumerate(customers)}, "201", sb.curl_tls())


def change(customers, action, key, ids=None):
    pr.post_many({c["supi"]: (pr.CHANGES, {
        "idempotencyKey": key + c["supi"], "supi": c["supi"], "action": action,
        **({"productOfferingId": ids[OTHER_PRODUCT, c["segment"]]} if ids else {})}) for c in customers}, "200", sb.curl_tls())


def paid(customers, rating_group, eur):
    for c in customers:
        c["charges"].append([rating_group, eur * pr.FACTOR[c["segment"]]])


def day(people):
    for _, act, eur in pr.EVERY_SERVICE:
        pr.charge([(c["supi"], act, 0) for c in people], "day", say=lambda _: None)
        paid(people, act[1], eur)


def random_use(people, draw):
    """Each customer gets a list of requests; two sessions are mixed with each other and with single requests."""
    plans = []
    for c in people:
        lanes = []
        for lane in range(3):
            steps = []
            for _ in range(draw.randint(2, 4)):
                kind = draw.choice(("data", "wifi") if lane < 2 else ("drone", "vehicle", "tags", "calls"))
                group, price = MODEL[kind]
                amount = draw.randint(1, 1500) if lane < 2 else draw.randint(1, 40)
                paid([c], group, amount * price)
                if lane < 2:
                    act = pr.volume(amount, rat="WLAN" if kind == "wifi" else None)
                    steps += [(lane, act, n) for n in range(1, act[3] + 1)]
                else:
                    steps.append((lane, pr.api_call(amount, group), 1))
            lanes.append(steps)
        plan = []
        while any(lanes):
            plan.append(draw.choice([lane for lane in lanes if lane]).pop(0))
        plans.append(plan)
    at, sent = {}, 0
    for turn in range(max(map(len, plans))):
        now = [(c, plan[turn]) for c, plan in zip(people, plans) if turn < len(plan)]
        requests, wants = [], []
        for c, (lane, act, n) in now:
            action = pr.step(n, act[3]) if act[0] == "session" else "create"
            body = act[2](c["supi"], n)
            if act[0] == "session":
                body["pDUSessionChargingInformation"]["pduSessionInformation"]["pduSessionID"] = 5 + lane
            requests.append((rs.SESSIONS if action == "create" else at[c["supi"], lane] + "/" + action, body, None))
            wants.append({"create": "201", "update": "200", "release": "204"}[action])
        for (c, (lane, act, n)), want, answer in zip(now, wants, chf(requests)):
            expect("random use of " + c["supi"], [answer], want)
            if n == 1:
                at[c["supi"], lane] = answer[1]
        sent += len(requests)
    return sent


def twice(people):
    """First and second at the same moment (one of them may be told to ask again), then a third after the answer."""
    act = pr.api_call(10, pr.DRONE_TRAFFIC)
    first = [(rs.SESSIONS, act[2](c["supi"], 1), "twice-" + c["supi"]) for c in people]
    answers = chf(first + first)
    for a, b in zip(answers, answers[len(first):]):
        if sorted((a[0], b[0])) not in (["201", "201"], ["201", "503"]):
            raise SystemExit("WRONG the same request twice: HTTP %s and %s" % (a[0], b[0]))
    third = chf(first)
    expect("the same request again", third, "201")
    for a, b, c in zip(answers, answers[len(first):], third):
        if {x[1] for x in (a, b) if x[0] == "201"} != {c[1]}:
            raise SystemExit("WRONG the repeated request got another answer")
    paid(people, pr.DRONE_TRAFFIC, 0.9)
    session = pr.volume(500)
    where = None
    for n in (1, 2, 3):
        action = pr.step(n, 3)
        requests = [(rs.SESSIONS if n == 1 else where[i] + "/" + action, session[2](c["supi"], n), "twice-%d-%s" % (n, c["supi"]))
                    for i, c in enumerate(people)]
        answers = chf(requests)
        for again in (answers, chf(requests)):
            expect("a session, each request twice", again, {"create": "201", "update": "200", "release": "204"}[action])
        where = [a[1] for a in answers] if n == 1 else where
    paid(people, pr.DATA, 0.4)


def last_cent(people):
    one = pr.before_served(pr.api_call(1, pr.TAGS))
    for _ in range(CENTS):
        expect("a balance that is enough", chf([event(c["supi"], one) for c in people]), "201")
        paid(people, pr.TAGS, 0.05)
    for _ in range(2):
        expect("an empty balance", chf([event(c["supi"], one) for c in people]), "403", "QUOTA_LIMIT_REACHED")
        paid(people, pr.TAGS, 0.0)
        if _ == 0:
            top_up = [(BALANCE + "/topupBalance", {"bucket": {"id": c["bucket"]}, "amount": {
                "amount": 0.05 * pr.FACTOR[c["segment"]], "units": "EUR"}}, None) for c in people]
            expect("a top-up", ask(top_up, sb.curl_tls()), "201")
            for c in people:
                c["start"] += 0.05 * pr.FACTOR[c["segment"]]
            expect("a balance after the top-up", chf([event(c["supi"], one) for c in people]), "201")
            paid(people, pr.TAGS, 0.05)


def rush(people):
    act = pr.before_served(pr.api_call(10, pr.DRONE_TRAFFIC))
    answers = chf([event(c["supi"], act) for c in people])
    for c, answer in zip(people, answers):
        expect("a rush", [answer], "201" if answer[0] == "201" else "403", None if answer[0] == "201" else "QUOTA_LIMIT_REACHED")
        paid([c], pr.DRONE_TRAFFIC, 0.9 if answer[0] == "201" else 0.0)
    got = sum(a[0] == "201" for a in answers)
    if got != RUSH_FITS[people[0]["segment"]]:
        raise SystemExit("WRONG %s: %d of %d people were served, expected %d"
                         % (people[0]["bucket"], got, len(people), RUSH_FITS[people[0]["segment"]]))
    return got


def product(people, ids):
    act = pr.api_call(10, pr.DRONE_TRAFFIC)
    for eur in (0.9, 0.5):
        expect("a changed product", chf([event(c["supi"], act) for c in people]), "201")
        paid(people, pr.DRONE_TRAFFIC, eur)
        if eur == 0.9:
            change(people, "modify", "change-", ids)


def pause(people):
    act = pr.before_served(pr.api_call(10, pr.TAGS))
    for action, want, cause, eur in ((None, "201", None, 0.2), ("suspend", "403", "END_USER_REQUEST_DENIED", 0.0), ("resume", "201", None, 0.2)):
        if action:
            change(people, action, action + "-")
        expect("a customer who is %s" % (action or "active"), chf([event(c["supi"], act) for c in people]), want, cause)
        paid(people, pr.TAGS, eur)


def asked(partners, people):
    """Ten requests of each partner about one person, and one about somebody whom nobody knows."""
    act = pr.api_call(10, pr.PARTNERS)
    for number in ([c["msisdn"] for c in people], ["99900000000009"] * len(people)):
        requests = [event(c["supi"], act) for c in partners]
        for (_, body, _), n in zip(requests, number):
            body["nEFChargingInformation"] = {**body["nEFChargingInformation"], "externalIndividualIdentifier": "msisdn-" + n}
        expect("a request about a person", chf(requests), "201")
        paid(partners, pr.PARTNERS, 0.5)
    for partner, person in zip(partners, people):
        person["start"] += 0.4 * 0.5 * pr.FACTOR[partner["segment"]]
    expect("a request of the person", chf([event(c["supi"], act) for c in people]), "201")
    paid(people, pr.PARTNERS, 0.5)


def crash_requests(people, n):
    act = pr.volume(500)
    return [(rs.SESSIONS if n == 1 else c["session"] + "/" + pr.step(n, 3), act[2](c["supi"], n), "crash-%d-%s" % (n, c["supi"]))
            for c in people]


def crash_begins(people):
    answers = chf(crash_requests(people, 1))
    expect("a session", answers, "201")
    for c, answer in zip(people, answers):
        c["session"] = answer[1]
    expect("a session in use", chf(crash_requests(people, 2)), "200")


def crash_ends(people):
    """The CHF is another process now. The SMF did not get the last answer and asks again, then the session goes on."""
    expect("the same report after the crash", chf(crash_requests(people, 2)), "200")
    expect("the end of a session after the crash", chf(crash_requests(people, 3)), "204")
    paid(people, pr.DATA, 0.4)


def of(state, *patterns):
    return [c for c in state["customers"] if c["pattern"] in patterns]


def save(path, state):
    with open(path, "w") as f:
        json.dump(state, f)


def cmd_run(args):
    seed = args.seed if args.seed is not None else int(time.time())
    state = {"customers": customers_of(args.first_imsi, args.each), "seed": seed}
    ids = pr.make_offerings(OFFERINGS)
    for i, c in enumerate(state["customers"]):
        c["msisdn"] = str(args.first_msisdn + i)
    order(state["customers"], ids, args.first_msisdn)
    print("%d customers %s to %s; seed %d" % (len(state["customers"]), state["customers"][0]["supi"], state["customers"][-1]["supi"],
                                              seed), flush=True)
    time.sleep(args.wait)
    rs.token()  # registers this client at the NRF
    day(of(state, "day"))
    sent = random_use(of(state, "random"), random.Random(seed))
    print("random: %d requests" % sent)
    twice(of(state, "twice"))
    last_cent(of(state, "last cent"))
    for pattern in ("rush", "limit"):
        for segment in pr.SEGMENTS:
            people = [c for c in of(state, pattern) if c["segment"] == segment]
            print("%s, %s: %d of %d served" % (pattern, segment.lower(), rush(people), len(people)))
    product(of(state, "product"), ids)
    pause(of(state, "pause"))
    asked(of(state, "partner"), of(state, "asked"))
    crash_begins(of(state, "crash"))
    save(args.state, state)
    print("%d sessions are open for the crash" % len(of(state, "crash")))
    return 0


def cmd_resume(args):
    with open(args.state) as f:
        state = json.load(f)
    rs.token()
    crash_ends(of(state, "crash"))
    save(args.state, state)
    print("%d sessions ended after the crash" % len(of(state, "crash")))
    return 0


def cmd_check(args):
    with open(args.state) as f:
        customers = json.load(f)["customers"]
    charged, have, wrong = collections.defaultdict(list), {}, collections.defaultdict(list)
    with open(args.cdrs) as f:
        for line in f:
            supi, group, cost, _ = line.rstrip("\n").split("\t")
            charged[supi].append((int(group), float(cost)))
    with open(args.balances) as f:
        for line in f:
            bucket, remaining, reserved = line.rstrip("\n").split("\t")
            have[bucket] = (float(remaining), float(reserved or 0))
    spent, count = collections.Counter(), collections.Counter()
    for c in customers:
        spent[c["bucket"]] += sum(eur for _, eur in c["charges"]) if c["prepaid"] else 0
        count[c["pattern"]] += len(c["charges"])
    for c in customers:
        got, want = sorted(charged[c["supi"]]), sorted(map(tuple, c["charges"]))
        same = len(got) == len(want) and all(a[0] == b[0] and abs(a[1] - b[1]) <= pr.TOLERANCE for a, b in zip(got, want))
        remaining, reserved = have.get(c["bucket"], (float("nan"), 0.0))
        left = (c["start"] if c["prepaid"] else max(0.0, c["start"] - pr.START)) - spent[c["bucket"]]
        if not (same and want and abs(remaining - left) <= pr.TOLERANCE and abs(reserved) <= pr.TOLERANCE and left > -pr.TOLERANCE):
            wrong[c["pattern"]].append("WRONG %s, %s: charged %s, expected %s; balance %.6f and %.6f held, expected %.6f and 0"
                                       % (c["pattern"], c["supi"], got, want, remaining, reserved, left))
    for pattern in (*PATTERNS, "rush", "limit"):
        people = [c for c in customers if c["pattern"] == pattern]
        print("%s %-10s %3d customers, %4d charges, EUR %.6f"
              % ("WRONG" if wrong[pattern] else "ok   ", pattern, len(people), count[pattern],
                 sum(eur for c in people for _, eur in c["charges"])))
    faults = [line for lines in wrong.values() for line in lines]
    print("\n".join(faults[:20]))
    print("%d patterns, %d customers, %d charges, %d wrong" % (len(count), len(customers), sum(count.values()), len(faults)))
    return 1 if faults or len(count) != len(PATTERNS) + 2 else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    for name, function in (("shared-balances", cmd_shared), ("run", cmd_run), ("resume", cmd_resume), ("check", cmd_check)):
        c = commands.add_parser(name)
        c.set_defaults(function=function)
        if name in ("shared-balances", "run"):
            c.add_argument("--first-imsi", type=int, required=True)
            c.add_argument("--each", type=int, default=10, help="customers of each segment for each pattern of one person")
        if name != "shared-balances":
            c.add_argument("--state", required=True)
        if name == "run":
            c.add_argument("--first-msisdn", type=int, required=True)
            c.add_argument("--seed", type=int, help="of the random use; printed, so that a run can be repeated")
            c.add_argument("--wait", type=float, default=35, help="seconds until the CHF has read the catalogue")
        if name == "check":
            c.add_argument("--cdrs", required=True)
            c.add_argument("--balances", required=True)
    args = parser.parse_args()
    return args.function(args)


if __name__ == "__main__":
    sys.exit(main())
