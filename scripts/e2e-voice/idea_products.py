#!/usr/bin/env python3
"""The products of docs/PRODUCT_IDEAS.md on the real CHF, catalogue, provisioning and balances (ADR-1001 to ADR-1003).

  idea_products.py run   --first-imsi N --first-msisdn N --state state.json
  idea_products.py check --state state.json --cdrs cdrs.tsv --balances balances.tsv
  idea_products.py bills --state state.json --period-start S --period-end S

Each product is played for a consumer and for an enterprise, who pays half, with --times more than once,
every second time with postpaid people. Its amounts are worked out by hand.
`run` stops at a wrong answer; `check` compares every charge and every balance; `bills`
compares the bill of every postpaid person. What another part of the network would tell the
CHF (a car moves, a drone arrived, a slice is busy) is told by this script here: that part is simulated.
"""
import argparse
import collections
import json
import subprocess
import sys
import threading
import time

import product_round as pr
import roaming_sessions as rs
import seed_bundles as sb

PURSES = sb.ORDERS.replace("customerOrder", "purse")
LIMITS = sb.ORDERS.replace("customerOrder", "companyLimit")
FACTS = rs.CHF + "/chf-admin/v1/facts/"
START = 100.0
CLOCK = 0.005  # seconds that the clocks here and at the CHF, on one computer, may differ
p, gb = pr.p, pr.gb
V, D, T, L, A, N, E, S, M, W = (pr.CONNECTED, pr.DRONE_TRAFFIC, pr.TAGS, pr.PARTNERS, pr.ANALYTICS, pr.NEARBY, pr.EDGE, pr.SMS,
                                pr.MMS, pr.VONR)


class Wrong(Exception):
    pass


def price(name, group, amount, unit, eur, scope=None, **rules):
    """rules: personSharePercent, share, chargedWhile, chargedIf, refuseIf, freeBelowSeconds, cheapest. A share "to" @role is theirs."""
    return {**p(name, group, amount, unit, eur, scope), "rules": rules}


def is_(fact, value=True, otherwise=0):
    return {"fact": fact, "is": value, **({"otherwisePercent": otherwise} if otherwise else {})}


def not_(fact, value=True):
    return {"fact": fact, "isNot": value}


TOKENS, TOKENS_LOCK = {}, threading.Lock()


def token(scope):
    """One for all, a new one each five minutes."""
    with TOKENS_LOCK:
        got, at = TOKENS.get(scope, (None, 0))
        if time.time() - at > 300:
            got, at = pr.token(scope), time.time()
            TOKENS[scope] = (got, at)
        return got


def http(method, url, body=None, bearer=None, key=None):
    tls = sb.curl_tls() if bearer is None else rs.tls()
    lines = ["url = " + sb.quoted(url), "request = " + method, 'write-out = "\\n%{http_code} %header{location}"', "silent", "max-time = 30"]
    lines += ["%s = %s" % (tls[k][2:], sb.quoted(tls[k + 1])) for k in (0, 2, 4)]
    if body is not None:
        lines += ['header = "content-type: application/json"', "data-binary = " + sb.quoted(json.dumps(body))]
    lines += ["header = " + sb.quoted("authorization: Bearer " + bearer)] if bearer else []
    lines += ["header = " + sb.quoted("3gpp-Sbi-Request-Info: idempotency-key=" + key)] if key else []
    out = subprocess.run(["curl", "-K", "-"], input="\n".join(lines), capture_output=True, text=True).stdout
    text, _, last = out.rpartition("\n")
    status, _, where = last.partition(" ")
    return status, where.strip(), text


def first_part(start, change, end):
    """The least and the most that the time before the change can be of the whole. The CHF takes the moment of each while it
    answers, so it lies between sending the request and having the answer."""
    def part(s, c, e):
        return min(1.0, max(0.0, (c - s) / max(e - s, 1e-9)))
    return (part(start[1] + CLOCK, change[0] - CLOCK, end[1] + CLOCK), part(start[0] - CLOCK, change[1] + CLOCK, end[0] - CLOCK))


class Play:
    """One product for one segment. `people`: {role: product or None}, each with a balance of its own. With `postpaid`
    that balance stays as it is: what a person pays for the own use goes on the bill, and is checked by the charges."""

    postpaid = False

    def __init__(self, name, segment, people, script, first_imsi):
        self.name, self.segment, self.script, self.factor = name, segment, script, pr.FACTOR[segment]
        self.who, self.product = {}, people
        for i, role in enumerate(people):
            self.who[role] = "imsi-%015d" % (first_imsi + i)
        self.money = dict.fromkeys(people, START)  # what each balance has to be at the end
        self.slack = dict.fromkeys(people, 0.0)
        self.billed = dict.fromkeys(people, 0.0)  # of a postpaid person: EUR on the own bill
        self.charges = []  # [role, rating group, EUR, slack]
        self.purse = "purse-%d" % first_imsi
        self.fault = False
        self.times = []  # of part_of_time, to explain a difference

    def call(self, method, url, body, want, chf=False, key=None):
        scope = "chf-admin" if "/chf-admin/" in url else "nchf-convergedcharging"
        status, where, text = http(method, url, body, token(scope) if chf else None, key)
        if status != want:
            raise Wrong("HTTP %s, expected %s: %s %s: %s" % (status, want, method, url, text[:200]))
        return where, text

    def paid(self, role, group, eur, by=None, slack=0.0):
        """`by`: the role whose balance pays, "purse", or the user."""
        eur *= self.factor
        self.charges.append([role, group, eur, slack])
        if by != "purse" and not (self.postpaid and by in (None, role)):
            self.money[by or role] -= eur
            self.slack[by or role] += slack
        elif by != "purse":
            self.billed[role] += eur
            self.slack[role] += slack

    def bought(self, role, eur):
        if self.postpaid:
            self.billed[role] += eur * self.factor
        else:
            self.gets(role, -eur)

    def gets(self, role, eur, slack=0.0):
        self.money[role] += eur * self.factor
        self.slack[role] += slack

    def fact(self, about, name, value, seconds=None):
        until = {"until": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(time.time() + seconds))} if seconds else {}
        self.call("PUT", FACTS + self.who.get(about, about) + "/" + name, {"value": value, **until}, "204", chf=True)

    def event(self, role, act, eur, by=None, about=None, group=None):
        """Paid at once. `about`: the role of the person whom an API request is about."""
        body = act[2](self.who[role], 1)
        if about or group:
            body["nEFChargingInformation"] = {
                **body["nEFChargingInformation"],
                **({"externalIndividualIdentifier": "msisdn-" + self.msisdn[about]} if about else {}),
                **({"externalGroupIdentifier": group} if group else {})}
        self.call("POST", rs.SESSIONS, body, "201", chf=True)
        self.paid(role, act[1], eur, by)

    def refused(self, role, act):
        status, _, text = http("POST", rs.SESSIONS, pr.before_served(act)[2](self.who[role], 1), token("nchf-convergedcharging"))
        if status not in ("402", "403"):
            raise Wrong("HTTP %s, expected a refusal: %s" % (status, text[:200]))
        self.charges.append([role, act[1], 0.0, 0.0])

    def begin(self, role, act):
        where, text = self.call("POST", rs.SESSIONS, act[2](self.who[role], 1), "201", chf=True)
        self.created = time.time()
        for n in range(2, act[3] + 1):
            if any("grantedUnit" not in unit for unit in json.loads(text)["multipleUnitInformation"]):
                raise Wrong("nothing was granted: " + text)
            if n < act[3]:
                _, text = self.call("POST", where + "/update", act[2](self.who[role], n), "200", chf=True)
        return where, role, act

    def end(self, session, eur, by=None, slack=0.0):
        where, role, act = session
        self.call("POST", where + "/release", act[2](self.who[role], act[3]), "204", chf=True)
        self.paid(role, act[1], eur, by, slack)

    def use(self, role, act, eur, by=None):
        self.end(self.begin(role, act), eur, by)

    def part_of_time(self, role, act, eur, about, fact, values, charged):
        """A session of two seconds in which the fact changes half way; it costs EUR `eur` x the part that is charged."""
        self.fact(about, fact, values[0])
        began = time.time()
        session = self.begin(role, act)
        created = self.created  # the CHF counts from the first request on, not from an update
        time.sleep(1)
        changing = time.time()
        self.fact(about, fact, values[1])
        changed = time.time()
        time.sleep(1)
        ending = time.time()
        where, _, _ = session
        self.call("POST", where + "/release", act[2](self.who[role], act[3]), "204", chf=True)
        ended = time.time()
        low, high = first_part((began, created), (changing, changed), (ending, ended))
        costs = [eur * (first * charged[0] + (1 - first) * charged[1]) for first in (low, high)]
        cost = sum(costs) / 2
        self.paid(role, act[1], cost, slack=abs(costs[1] - costs[0]) / 2 * self.factor)
        self.times.append([began, created, changing, changed, ending, ended])
        return cost

    def open(self, amount, members, **more):
        """Paid by the role `owner`, or by more["owners"]."""
        owners = more.pop("owners", ["owner"])
        names = {k: self.who.get(v, v) if isinstance(v, str) else v for k, v in more.items()}
        self.call("POST", PURSES, {"purse": self.purse, "owners": [self.who[o] for o in owners], "amount": amount * self.factor,
                                   "members": [self.who.get(m, m) for m in members], **names}, "201")
        for o in owners:
            self.gets(o, -amount / len(owners))

    def limit(self, party, amount):
        self.call("POST", LIMITS, {"company": self.purse, "party": self.who.get(party, party), "amount": amount * self.factor,
                                   "period": "none"}, "200")

    def change(self, what, body):
        return json.loads(self.call("POST", PURSES + "/" + self.purse + "/" + what, body, "200")[1])

    def close(self, rest, to=("owner",)):
        got = self.change("close", {})
        if got["state"] != "closed" or abs(got["rest"] - rest * self.factor) > 1e-6:
            raise Wrong("the purse has %s left (%s), expected %f" % (got.get("rest"), got["state"], rest * self.factor))
        for role in to:
            self.gets(role, rest / len(to))


api, vol = pr.api_call, pr.volume
V2X_LINK, CONTROL = {"slice_": pr.V2X}, {"slice_": pr.URLLC}


def minutes(n, group=pr.DATA, **where):
    return pr.n40(group, time=60 * n, **where)


# --- You earn -------------------------------------------------------------------------------------------------------------
def ask_me(w):
    w.event("app", api(10, L), 0.5, about="person")
    w.gets("person", 0.2)


def shop(w):
    w.event("shop", api(1, L), 0.4, about="person")
    w.gets("person", 0.32)


def landlord(w):
    w.use("guest", vol(500, rat="WLAN"), 0.5)
    w.gets("landlord", 0.1)
    w.use("guest", vol(500), 1.0)  # not over the owner's Wi-Fi


def lend_edge(w):
    w.event("user", pr.edge(10), 0.2)
    w.gets("lender", 0.06)


def royalty(w):
    w.use("user", vol(1000, dnn="game"), 2.0)
    w.gets("app", 0.2)


def crowd(w):
    """The city's requests fill a purse, which goes in equal parts to those who were there and agreed."""
    w.open(3.0, ["a", "b"], restTo="members")
    w.event("city", api(20, A), 2.0)
    w.close(3.0, ("a", "b"))


def one_hour(w):
    number = "msisdn-" + w.msisdn["person"]
    w.fact(number, "consent", True, seconds=2)
    w.event("app", api(10, L), 0.5, about="person")
    w.gets("person", 0.25)
    time.sleep(3)
    w.event("app", api(10, L), 0.0, about="person")


# --- A broken promise costs nothing -----------------------------------------------------------------------------------------
def quality(w):
    w.part_of_time("car", minutes(10, **V2X_LINK), 2.0, "car", "quality-missed", (False, True), (1, 0))


def no_wait(w):
    w.part_of_time("user", minutes(10), 1.0, "user", "told-to-wait", (True, False), (0, 1))


def rain_check(w):
    """The pass is over; the minutes of the congested cell are added to it."""
    w.fact("user", "rain-check", True, seconds=2)
    w.use("user", vol(500), 0.0)
    time.sleep(3)
    w.use("user", vol(500), 1.0)


def forecast(w):
    for true, eur in ((True, 0.5), (False, 0.0)):
        session = w.begin("company", held(A, 10))
        w.fact("company", "forecast-true", true)
        w.end(session, eur)


def on_time(w):
    for late, eur in ((False, 0.1), (True, 0.0)):
        session = w.begin("sender", held(S, 1))
        w.fact("sender", "late", late)
        w.end(session, eur)


def exact_time(w):
    w.part_of_time("factory", minutes(60), 6.0, "factory", "clock-exact", (True, False), (1, 0))


def deadline(w):
    for hours, eur in ((0, 10.0), (3, 6.0), (9, 0.0)):
        w.fact("company", "hours-late", hours)
        w.use("company", minutes(60, **CONTROL), eur)


def slow_free(w):
    """The CHF's own counter `speed-limit` of config/chf.json has its last step at EUR 30 a month."""
    w.use("user", minutes(10), 1.0)
    w.event("user", api(1, L), 70.0)
    w.use("user", minutes(10), 0.0)


# --- Pay for the result -----------------------------------------------------------------------------------------------------
def held(group, units):
    """A service that is held first and settled at its end (ECUR, TS 32.290)."""
    def body(supi, sequence):
        usage = {"ratingGroup": group}
        if sequence == 1:
            usage["requestedUnit"] = {"serviceSpecificUnits": units}
        else:
            usage["usedUnitContainer"] = [{"localSequenceNumber": sequence, "serviceSpecificUnits": units}]
        return {"nfConsumerIdentification": {"nodeFunctionality": "NEF"}, "invocationTimeStamp": pr.now(),
                "invocationSequenceNumber": sequence, "subscriberIdentifier": supi, "multipleUnitUsage": [usage]}
    return ("session", group, body, 2)


def result(role, act, fact, eur, good=True):
    def play(w):
        for value, cost in ((good, eur), (not good, 0.0)):
            session = w.begin(role, act)
            w.fact(role, fact, value)
            w.end(session, cost)
    return play


def found_or_free(w):
    """The NEF charges the notification with the tag, not the search (`only_results`, ADR-1010). 0: not delivered."""
    for units, eur in ((0, 0.0), (1, 0.5)):
        w.event("worker", api(units, T), eur)


def pick_up(w):
    w.event("driver", pr.nearby(1), 0.5)


def login(w):
    w.event("partner", api(3, L), 0.3)


def answered(w):
    w.use("firm", minutes(1, W), 0.1)
    short = pr.n40(W, time=9)
    w.use("firm", short, 0.0)


def seen(w):
    submission, retrieval = pr.mms(1), pr.event("MMS_Node", M, 1, {"mMSChargingInformation": {"messageType": "retrieval"}})
    w.event("sender", submission, 0.0)
    w.event("sender", retrieval, 0.06)


def proof(w):
    w.event("truck", api(2, L), 0.6)


# --- Purses -----------------------------------------------------------------------------------------------------------------
def shipment(w):
    w.open(10.0, ["warehouse", "drone", "truck"])
    w.limit("drone", 2.0)
    w.event("warehouse", api(10, T), 0.2, by="purse")
    w.event("drone", api(10, D), 1.0, by="purse")
    w.refused("drone", api(20, D))
    w.use("truck", vol(500, **V2X_LINK), 1.0, by="purse")
    w.close(7.8)
    w.use("truck", vol(500, **V2X_LINK), 1.0)  # its own balance again


def site(w):
    w.open(20.0, ["crane", "crew"])
    w.limit("crane", 5.0)
    w.use("crane", vol(1000, **CONTROL), 4.0, by="purse")
    w.refused("crane", api(20, D))
    w.use("crew", vol(1000), 2.0, by="purse")
    w.close(14.0)


def trip(w):
    # Long enough for the three uses on a busy computer.
    until = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(time.time() + 15))
    w.open(20.0, ["pupil", "teacher"], until=until)
    w.limit("pupil", 3.0)
    w.event("pupil", pr.sms(10), 0.5, by="purse")
    w.event("pupil", pr.nearby(10), 0.4, by="purse")
    w.use("teacher", minutes(10, W), 0.5, by="purse")
    for _ in range(60):  # it ends by itself, at the next check of the provisioning
        time.sleep(0.5)
        got = json.loads(w.call("GET", PURSES + "/" + w.purse, None, "200")[1])
        if got["state"] == "closed":
            break
    if got.get("rest") is None or abs(got["rest"] - 18.6 * w.factor) > 1e-6:
        raise Wrong("the trip's purse: %s" % got)
    w.gets("owner", 18.6)


def two_keys(w):
    w.open(30.0, ["parcel"], payTo="seller", confirmBy=["buyer", "seller"])
    w.event("parcel", api(10, T), 0.2, by="purse")
    if w.change("confirm", {"party": "seller"})["state"] != "open":
        raise Wrong("one key opened the purse")
    if w.change("confirm", {"party": "buyer"})["state"] != "closed":
        raise Wrong("two keys did not close the purse")
    w.gets("seller", 29.8)


def disaster(w):
    """The people are added when they come into the warned area and taken out when they leave it."""
    w.open(10.0, ["a"])
    w.use("a", vol(500), 1.0, by="purse")
    w.use("b", vol(500), 1.0)
    w.change("members", {"add": [w.who["b"]]})
    w.use("b", vol(500), 1.0, by="purse")
    w.change("members", {"remove": [w.who["b"]]})
    w.use("b", vol(500), 1.0)
    w.close(8.0)


def care(w):
    w.open(30.0, ["grandparent", "tag", "nurse"])
    w.limit("grandparent", 16.0)  # a call holds EUR 5 for each of its three grants
    w.limit("tag", 1.0)
    w.use("grandparent", minutes(30, W), 1.5, by="purse")
    w.event("tag", api(10, T), 0.2, by="purse")
    w.refused("tag", api(100, T))
    w.event("nurse", api(5, L), 0.5, by="purse")
    w.close(27.8)


def stall(w):
    w.open(12.0, ["till", "camera"])
    w.limit("till", 3.0)
    w.limit("camera", 5.0)
    w.event("till", api(20, L), 2.0, by="purse")
    w.refused("till", api(20, L))
    w.use("camera", vol(1000), 2.0, by="purse")
    w.close(8.0)


# --- The price follows the network ------------------------------------------------------------------------------------------
def by_load(role, about, fact, steps, act):
    def play(w):
        for value, eur in steps:
            w.fact(about, fact, value)
            w.use(role, act, eur)
    return play


def fixed_at_start(w):
    """The price of the start stays, also when the network fills up; the next use has the new one."""
    w.fact("user", "slice-load", 20)
    session = w.begin("user", vol(500))
    w.fact("user", "slice-load", 90)
    w.end(session, 0.5)
    w.use("user", vol(500), 1.0)


def move_over(w):
    """The network asks people in a crowd to go to Wi-Fi and pays each who does."""
    w.use("user", vol(500, rat="WLAN"), 0.0)
    w.event("operator", api(1, L), 0.1, about="user")
    w.gets("user", 0.1)


def energy_budget(w):
    """The balance and the prices are in kWh; when the month's budget is gone, nothing more is served."""
    w.use("company", vol(1000), 0.5)
    w.fact("company", "budget-used", True)
    w.refused("company", api(1, L))


# --- Together it is cheaper -------------------------------------------------------------------------------------------------
def in_a_group(role, act, fact, steps):
    def play(w):
        group = "group-" + w.purse
        for size, eur in steps:
            w.fact(group, fact, size)
            w.event(role, act, eur, group=group)
    return play


def shared_ride(w):
    w.open(3.0, ["car"], owners=["a", "b", "c"])
    w.use("car", vol(1000, **V2X_LINK), 1.2, by="purse")
    w.close(1.8, ("a", "b", "c"))


# --- It costs only while it matters -----------------------------------------------------------------------------------------
def while_true(role, act, eur, fact, otherwise=0.0):
    def play(w):
        w.part_of_time(role, act, eur, role, fact, (True, False), (1, otherwise))
    return play


def second_pilot(w):
    w.part_of_time("drone", minutes(10), 2.0, "drone", "c2-mode",
                   ("NETWORK_ASSISTED_C2_COMMUNICATION", "DIRECT_C2_COMMUNICATION"), (1, 0.1))


def cheapest_door(w):
    """Two products; the session takes the one that is cheaper where it is."""
    w.call("POST", pr.CHANGES, {"idempotencyKey": "second-" + w.who["user"], "supi": w.who["user"], "action": "buy",
                                "productOfferingId": w.ids["travel door"]}, "200")
    w.bought("user", 1.0)
    time.sleep(1)
    w.use("user", vol(500), 0.5)
    w.use("user", vol(500, serving=pr.PARTNER), 1.0)


# --- Giving and protecting --------------------------------------------------------------------------------------------------
def give(w):
    w.open(5.0, ["friend"], payTo="friend", confirmBy=["friend"])
    w.change("confirm", {"party": "friend"})
    w.gets("friend", 5.0)


def leftovers(w):
    w.open(5.0, ["user"], restTo="school", owners=["user"])
    w.use("user", vol(500), 1.0, by="purse")
    w.close(4.0, ("school",))


def loan(w):
    w.open(4.0, ["neighbour"], repaidBy="neighbour")
    w.use("neighbour", vol(500), 1.0, by="purse")
    w.close(3.0)
    w.gets("neighbour", -1.0)
    w.gets("owner", 1.0)


def strange(w):
    w.event("user", api(5, L), 0.5)
    w.fact("user", "strange", True)
    w.refused("user", api(5, L))
    w.fact("user", "strange", False)
    session = w.begin("user", vol(500))
    w.fact("user", "strange", True)
    _, text = w.call("POST", session[0] + "/update", session[2][2](w.who["user"], 3), "200", chf=True)
    if "grantedUnit" in text or "END_USER_SERVICE_DENIED" not in text:
        raise Wrong("a running session went on: " + text)
    w.end(session, 1.0)
    w.fact("user", "strange", False)
    w.event("user", api(5, L), 0.5)


def can_check(w):
    session = w.begin("user", vol(500))
    w.end(session, 1.0)
    ref = session[0].rsplit("/", 1)[1]
    again = json.loads(w.call("GET", rs.CHF + "/chf-admin/v1/charges/" + ref, None, "200", chf=True)[1])["calculatedAgain"]
    if not again["agrees"] or abs(again["amountAgain"] - 1.0 * w.factor) > 1e-6:
        raise Wrong("the charge calculated again: %s" % again)


# Consumer prices by product; the first that fits is taken.
GENERAL = [gb("data", 2.0), p("API request", L, 100, "unit", 10.0), p("drone request", D, 100, "unit", 10.0),
           p("tag request", T, 100, "unit", 2.0), p("calls", W, 100, "MIN", 5.0), p("SMS", S, 100, "unit", 5.0),
           p("match", N, 100, "unit", 4.0)]
PRODUCTS = {
    "general": GENERAL,
    "asks": [price("location request", L, 100, "unit", 5.0, personSharePercent=40)],
    "shop": [price("a phone is near", L, 1, "unit", 0.4, personSharePercent=80)],
    "house": [price("the owner's Wi-Fi", pr.DATA, 1, "GB", 1.0, {"ratType": "WLAN"}, share={"percent": 20, "to": "@landlord"}),
              gb("elsewhere", 2.0)],
    "edge": [price("request", E, 100, "unit", 2.0, share={"percent": 30, "to": "@lender"})],
    "game": [price("game data", pr.DATA, 1, "GB", 2.0, {"dnnId": "game"}, share={"percent": 10, "to": "@app"})],
    "city": [p("how full is it", A, 100, "unit", 10.0)],
    "consent": [price("while agreed", L, 100, "unit", 5.0, {"fact.consent": True}, personSharePercent=50)],
    "driving": [price("remote driving", pr.DATA, 60, "MIN", 12.0, chargedWhile=not_("quality-missed"))],
    "no-wait": [price("minutes", pr.DATA, 60, "MIN", 6.0, chargedWhile=not_("told-to-wait"))],
    "rain check": [gb("time given back", 0.0, {"fact.rain-check": True}), gb("data", 2.0)],
    "forecast": [price("forecast", A, 100, "unit", 5.0, chargedIf=is_("forecast-true"))],
    "on time": [price("SMS", S, 1, "unit", 0.1, chargedIf=not_("late"))],
    "exact time": [price("network time", pr.DATA, 60, "MIN", 6.0, chargedWhile=is_("clock-exact"))],
    "deadline": [price("an hour, in time", pr.DATA, 60, "MIN", 10.0, {"fact.hours-late": [None, {"max": 0}]}),
                 price("up to 8 hours late", pr.DATA, 60, "MIN", 6.0, {"fact.hours-late": {"max": 8}}),
                 price("later", pr.DATA, 60, "MIN", 0.0)],
    "slow": [price("minutes", pr.DATA, 60, "MIN", 6.0, chargedWhile=not_("counter.speed-limit", "1-mbps")),
             p("a large purchase", L, 1, "unit", 70.0)],
    "arrival": [price("delivery flight", D, 1, "unit", 5.0, chargedIf=is_("arrived"))],
    "no flight": [price("preparation", D, 100, "unit", 10.0, chargedIf=not_("flight-refused"))],
    "found": [p("a tag found", T, 1, "unit", 0.5)],
    "taxi": [p("driver and guest met", N, 1, "unit", 0.5)],
    "login": [p("a real login", L, 100, "unit", 10.0)],
    "answered": [price("calls", W, 1, "MIN", 0.1, freeBelowSeconds=10)],
    "seen": [p("sent", M, 100, "unit", 0.0, {"MMS.messageType": "submission"}), p("opened", M, 100, "unit", 6.0)],
    "watch": [price("watch", L, 1, "unit", 1.0, chargedIf=is_("seen-again"))],
    "proof": [p("proof", L, 100, "unit", 30.0)],
    "quiet": [gb("quiet", 1.0, {"fact.slice-load": {"max": 30}}), gb("normal", 2.0)],
    "wait": [gb("in the quiet window", 0.4, {"fact.window": True}), gb("now", 2.0)],
    "move over": [gb("Wi-Fi", 0.0, {"ratType": "WLAN"}), gb("data", 2.0)],
    "operator": [price("a phone went to Wi-Fi", L, 1, "unit", 0.1, personSharePercent=100)],
    "last minute": [price("empty slice", pr.DATA, 60, "MIN", 1.0, {"fact.slice-load": {"max": 10}}),
                    price("half full", pr.DATA, 60, "MIN", 3.0, {"fact.slice-load": {"max": 50}}),
                    price("full price", pr.DATA, 60, "MIN", 8.0)],
    "green": [gb("little energy", 1.2, {"fact.wh-per-gb": {"max": 50}}), gb("normal", 2.0)],
    "energy": [gb("kWh of 1 GB", 0.5), price("request", L, 100, "unit", 1.0, refuseIf=is_("budget-used"))],
    "patient": [gb("when the network likes", 0.2, {"ratType": "NR_REDCAP", "fact.window": True}), gb("at once", 2.0)],
    "convoy": [p("10 or more", V, 100, "unit", 1.0, {"fact.vehicles": {"min": 10}}),
               p("5 or more", V, 100, "unit", 2.0, {"fact.vehicles": {"min": 5}}), p("alone", V, 100, "unit", 4.0)],
    "stadium": [gb("1,000 fans", 1.0, {"fact.slice-ues": {"min": 1000}}), gb("100 fans", 2.0, {"fact.slice-ues": {"min": 100}}),
                gb("first fans", 4.0)],
    "side by side": [gb("near a friend", 1.0, {"fact.friend-near": True}), gb("alone", 2.0)],
    "swarm": [p("ten drones", D, 100, "unit", 4.0, {"fact.drones": {"min": 10}}), p("one drone", D, 100, "unit", 10.0)],
    "ride": [gb("data of the car", 1.2)],
    "moves": [price("driving", pr.DATA, 60, "MIN", 6.0, chargedWhile=is_("moves"))],
    "guard": [price("outside its area", pr.DATA, 60, "MIN", 3.0, chargedWhile=is_("outside"))],
    "hands": [price("a person steers", pr.DATA, 60, "MIN", 12.0, chargedWhile=is_("person-steers"))],
    "second": [price("standby system", pr.DATA, 60, "MIN", 12.0,
                     chargedWhile=is_("c2-mode", "NETWORK_ASSISTED_C2_COMMUNICATION", otherwise=10))],
    "home door": [price("home", pr.DATA, 1, "GB", 1.0, {"roaming": False}, cheapest=True),
                  price("abroad", pr.DATA, 1, "GB", 9.0, cheapest=True)],
    "travel door": [price("everywhere", pr.DATA, 1, "GB", 2.0, cheapest=True)],
    "guarded": [price("request", L, 100, "unit", 10.0, refuseIf=is_("strange")),
                price("data", pr.DATA, 1, "GB", 2.0, refuseIf=is_("strange"))],
}
G = "general"
IDEAS = [  # (name as in docs/PRODUCT_IDEAS.md, {role: product}, what happens)
    ("Ask-me money", {"app": "asks", "person": G}, ask_me), ("Shop next door", {"shop": "shop", "person": G}, shop),
    ("Landlord's share", {"guest": "house", "landlord": G}, landlord), ("Lend your edge", {"user": "edge", "lender": G}, lend_edge),
    ("App royalty", {"user": "game", "app": G}, royalty), ("Crowd dividend", {"owner": G, "city": "city", "a": G, "b": G}, crowd),
    ("One-hour consent", {"app": "consent", "person": G}, one_hour), ("Quality or free", {"car": "driving"}, quality),
    ("No-wait promise", {"user": "no-wait"}, no_wait), ("Rain check", {"user": "rain check"}, rain_check),
    ("Forecast or free", {"company": "forecast"}, forecast), ("Message on time", {"sender": "on time"}, on_time),
    ("Exact time or free", {"factory": "exact time"}, exact_time), ("Slice by the deadline", {"company": "deadline"}, deadline),
    ("Slow is free", {"user": "slow"}, slow_free),
    ("Pay on arrival", {"drone": "arrival"}, result("drone", held(D, 1), "arrived", 5.0)),
    ("No flight, no fee", {"drone": "no flight"}, result("drone", held(D, 10), "flight-refused", 1.0, good=False)),
    ("Found or free", {"worker": "found"}, found_or_free),
    ("Pick-up match", {"driver": "taxi"}, pick_up), ("Login that counts", {"partner": "login"}, login),
    ("Answered calls only", {"firm": "answered"}, answered), ("Seen, then paid", {"sender": "seen"}, seen),
    ("Stolen phone watch", {"owner": "watch"}, result("owner", held(L, 1), "seen-again", 1.0)),
    ("Proof of place", {"truck": "proof"}, proof),
    ("Shipment purse", {"owner": G, "warehouse": G, "drone": G, "truck": G}, shipment),
    ("Building site purse", {"owner": G, "crane": "site", "crew": G}, site),
    ("Class trip purse", {"owner": G, "pupil": G, "teacher": G}, trip),
    ("Two-key purse", {"owner": G, "seller": G, "parcel": G}, two_keys),
    ("Disaster purse", {"owner": G, "a": G, "b": G}, disaster),
    ("Care purse", {"owner": G, "grandparent": G, "tag": G, "nurse": G}, care),
    ("Festival stall purse", {"owner": G, "till": G, "camera": G}, stall),
    ("Quiet network price", {"user": "quiet"}, fixed_at_start),
    ("It can wait", {"user": "wait"}, by_load("user", "user", "window", ((True, 0.2), (False, 1.0)), vol(500))),
    ("Move over and earn", {"user": "move over", "operator": "operator"}, move_over),
    ("Last-minute slice", {"user": "last minute"},
     by_load("user", "user", "slice-load", ((5, 1.0), (40, 3.0), (80, 8.0)), minutes(60))),
    ("Green data", {"user": "green"}, by_load("user", "user", "wh-per-gb", ((40, 0.6), (90, 1.0)), vol(500))),
    ("Energy budget", {"company": "energy"}, energy_budget),
    ("Patient machines", {"meter": "patient"},
     by_load("meter", "meter", "window", ((True, 0.1), (False, 1.0)), vol(500, rat="NR_REDCAP"))),
    ("Convoy price", {"truck": "convoy"}, in_a_group("truck", api(10, V), "vehicles", ((1, 0.4), (6, 0.2), (12, 0.1)))),
    ("Full stadium price", {"fan": "stadium"}, by_load("fan", "fan", "slice-ues", ((50, 2.0), (400, 1.0), (5000, 0.5)), vol(500))),
    ("Side by side", {"friend": "side by side"}, by_load("friend", "friend", "friend-near", ((True, 0.5), (False, 1.0)), vol(500))),
    ("Swarm price", {"drone": "swarm"}, in_a_group("drone", api(10, D), "drones", ((1, 1.0), (10, 0.4)))),
    ("Shared ride", {"car": "ride", "a": G, "b": G, "c": G}, shared_ride),
    ("Pay while it moves", {"car": "moves"}, while_true("car", minutes(10), 1.0, "moves")),
    ("Silent guard", {"tracker": "guard"}, while_true("tracker", minutes(10), 0.5, "outside")),
    ("Hands on the wheel", {"car": "hands"}, while_true("car", minutes(10), 2.0, "person-steers")),
    ("Second pilot", {"drone": "second"}, second_pilot),
    ("Cheapest door", {"user": "home door"}, cheapest_door), ("Give a kilometre", {"owner": G, "friend": G}, give),
    ("Leftovers that help", {"user": G, "school": G}, leftovers), ("Neighbour's loan", {"owner": G, "neighbour": G}, loan),
    ("Strange use stops", {"user": "guarded"}, strange), ("Bill you can check", {"user": G}, can_check),
]
PRODUCTS["site"] = [gb("control of the crane", 4.0, {"sNSSAI": pr.URLLC}), *GENERAL]


OFFERINGS = {}  # (offering, product, segment): its ID


def make_offerings(play):
    """The offerings of one play. Only one whose share names a balance of that play is not the same for all."""
    out = {}
    names = set(play.product.values()) | ({"travel door"} if "home door" in play.product.values() else set())
    for name in names:
        own = any("share" in item.get("rules", {}) for item in PRODUCTS[name])
        key = (name, play.name, play.segment)
        if not own and key in OFFERINGS:
            out[name] = OFFERINGS[key]
            continue
        made = []
        for item in PRODUCTS[name]:
            body = sb.price_body("LAB idea", {**item, "eur": item["eur"] * play.factor})
            for rule, value in item.get("rules", {}).items():
                if rule == "share":
                    value = {**value, "to": play.who[value["to"][1:]]}
                body["prodSpecCharValueUse"].append({"id": rule, "name": rule, "productSpecCharacteristicValue": [{"value": value}]})
            made.append({"id": sb.post(sb.CATALOG + "/productOfferingPrice", body)["id"]})
        more = {}
        if name == "travel door":
            made.append({"id": sb.post(sb.CATALOG + "/productOfferingPrice", {
                "name": "LAB idea: once", "priceType": "oneTime", "lifecycleStatus": "Active",
                "price": {"unit": "EUR", "value": 1.0 * play.factor}})["id"]})
            more = {"productOfferingTerm": [{"name": "duration", "duration": {"amount": 1, "units": "day"}}]}
        out[name] = sb.post(sb.CATALOG + "/productOffering", {
            **more, "name": "LAB idea: %s, %s" % (play.name, play.segment.lower()), "lifecycleStatus": "Active", "isSellable": True,
            "productOfferingPrice": made})["id"]
        OFFERINGS[key] = out[name]
    return out


def plays_of(first_imsi, times):
    out = []
    for _ in range(times):
        for segment in pr.SEGMENTS:
            for name, people, script in IDEAS:
                out.append(Play(name, segment, people, script, first_imsi))
                first_imsi += len(people)
    return out


def in_threads(work, items, threads):
    """work(item) for each, in the order of the items."""
    out, todo = [None] * len(items), list(enumerate(items))[::-1]

    def run():
        while todo:
            try:
                n, item = todo.pop()
            except IndexError:
                return
            out[n] = work(item)
    running = [threading.Thread(target=run) for _ in range(threads)]
    for t in running:
        t.start()
    for t in running:
        t.join()
    return out


def each_offering(plays, threads):
    """The first play of each product makes what the others share."""
    first = 2 * len(IDEAS)
    return in_threads(make_offerings, plays[:first], threads) + in_threads(make_offerings, plays[first:], threads)


def cmd_run(args):
    plays, number, orders = plays_of(args.first_imsi, args.times), args.first_msisdn, {}
    for n, (play, ids) in enumerate(zip(plays, each_offering(plays, args.threads))):
        play.ids, play.msisdn, play.postpaid = ids, {}, n // (2 * len(IDEAS)) % 2 == 1  # every second time
        for role, supi in play.who.items():
            play.msisdn[role] = str(number)
            orders[supi] = (sb.ORDERS, {
                "idempotencyKey": "idea-" + supi, "supi": supi, "msisdn": str(number), "segment": play.segment,
                "chargingMode": "POSTPAID" if play.postpaid else "PREPAID", "productOfferingId": ids[play.product[role]],
                "individual": {"givenName": "Idea", "familyName": role},
                "initialBalance": {"usageType": "monetary", "unit": "EUR", "amount": START}, "sim": {"k": "0" * 32, "opc": "1" * 32}})
            number += 1
    pr.post_many(orders, "201", sb.curl_tls())
    print("%d products, %d customers, %d of them postpaid, from %s on" % (
        len(IDEAS), len(orders), sum(len(x.who) for x in plays if x.postpaid), plays[0].who[next(iter(plays[0].who))]), flush=True)
    time.sleep(args.wait)
    rs.token()

    def one(play):
        try:
            play.script(play)
        except (Wrong, KeyError, ValueError) as e:
            play.fault = True
            return "WRONG %s, %s: %r" % (play.name, play.segment.lower(), e)
        return None
    faults = [fault for fault in in_threads(one, plays, args.threads) if fault]
    with open(args.state, "w") as f:
        json.dump([{"name": x.name, "segment": x.segment, "who": x.who, "money": x.money, "slack": x.slack, "charges": x.charges,
                    "purse": x.purse, "fault": x.fault, "times": x.times,
                    **({"billed": x.billed} if x.postpaid else {})} for x in plays], f)
    print("\n".join(faults[:40]))
    print("%d plays, %d stopped" % (len(plays), len(faults)))
    return 1 if faults else 0


def cmd_check(args):
    with open(args.state) as f:
        plays = json.load(f)
    charged, have = collections.defaultdict(list), {}
    with open(args.cdrs) as f:
        for line in f:
            supi, group, cost, _ = line.rstrip("\n").split("\t")
            charged[supi].append((int(group), float(cost)))
    with open(args.balances) as f:
        for line in f:
            bucket, remaining, reserved = line.rstrip("\n").split("\t")
            have[bucket] = (float(remaining), float(reserved or 0))
    wrong, good, count = [], collections.Counter(), 0
    for play in plays:
        faults = ["it stopped"] if play["fault"] else []
        for role, supi in play["who"].items():
            want = sorted((g, eur, slack) for r, g, eur, slack in play["charges"] if r == role and (eur > 0 or slack))
            got = sorted(x for x in charged[supi] if x[1] > 0)
            count += len(want)
            if len(got) != len(want) or any(a[0] != b[0] or abs(a[1] - b[1]) > pr.TOLERANCE + b[2] for a, b in zip(got, want)):
                faults.append("%s was charged %s, expected %s%s" % (role, got, [[round(x, 6) for x in w] for w in want],
                                                                    ", times %s" % play["times"] if play.get("times") else ""))
            remaining, reserved = have.get(supi, (float("nan"), 0.0))
            if not (abs(remaining - play["money"][role]) <= 2 * pr.TOLERANCE + play["slack"][role] and abs(reserved) <= pr.TOLERANCE):
                faults.append("%s has %.6f and %.6f held, expected %.6f" % (role, remaining, reserved, play["money"][role]))
        if any(abs(x) > pr.TOLERANCE for x in have.get(play["purse"], (0.0, 0.0))):
            faults.append("the purse still has %s" % (have[play["purse"]],))
        good[play["name"]] += not faults
        wrong += ["WRONG %s, %s: %s" % (play["name"], play["segment"].lower(), fault) for fault in faults]
    times = len(plays) // len(IDEAS)
    wide = collections.Counter(x["name"] for x in plays for _, _, eur, slack in x["charges"] if slack > 0.1 * max(eur, 0.1))
    if wide:
        print("slow answers, so checked only within more than 10 percent: " + ", ".join("%s %d" % x for x in sorted(wide.items())))
    for n, (name, _, _) in enumerate(IDEAS, 1):
        print("%s %2d %s" % ("ok   " if good[name] == times else "WRONG", n, name))
    print("\n".join(wrong[:40]))
    print("%d products, %d customers, %d charges, %d wrong" % (
        len(IDEAS), sum(len(x["who"]) for x in plays), count, sum(good[n] != times for n, _, _ in IDEAS)))
    return 1 if wrong else 0


def cmd_bills(args):
    """The bill of each postpaid person: the own use, and nothing that a purse or somebody else paid (ADR-1071)."""
    with open(args.state) as f:
        plays = [x for x in json.load(f) if "billed" in x and not x["fault"]]
    want = {"acc-" + supi: (x["billed"][role], x["slack"][role], x["name"]) for x in plays for role, supi in x["who"].items()}
    bills = pr.billing_api(args, {a: {"subscriberIdentifier": a.removeprefix("acc-")} for a in want})
    wrong = ["WRONG bill, %s, %s: EUR %.6f, expected %.6f" % (name, a, bills[a][0], eur) for a, (eur, slack, name) in want.items()
             if abs(bills[a][0] - eur) > 2 * pr.TOLERANCE + slack]
    print("\n".join(wrong[:40]))
    print("%d bills of postpaid people, EUR %.4f, %d wrong" % (len(want), sum(b[0] for b in bills.values()), len(wrong)))
    return 1 if wrong else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    run = commands.add_parser("run")
    run.set_defaults(function=cmd_run)
    run.add_argument("--first-imsi", type=int, required=True)
    run.add_argument("--first-msisdn", type=int, required=True)
    run.add_argument("--state", required=True)
    run.add_argument("--wait", type=float, default=35, help="seconds until the CHF has read the catalogue")
    run.add_argument("--times", type=int, default=1, help="plays of each product for each segment")
    run.add_argument("--threads", type=int, default=12)
    check = commands.add_parser("check")
    check.set_defaults(function=cmd_check)
    for name in ("--state", "--cdrs", "--balances"):
        check.add_argument(name, required=True)
    bills = commands.add_parser("bills")
    bills.set_defaults(function=cmd_bills)
    for name in ("--state", "--period-start", "--period-end"):
        bills.add_argument(name, required=True)
    args = parser.parse_args()
    return args.function(args)


if __name__ == "__main__":
    sys.exit(main())
