#!/usr/bin/env python3
"""The products of the README that the main run of a load run does not have, charged and checked one by one.

  product_round.py run    --first-imsi N --first-msisdn N --out expected.json
  product_round.py check  --expected expected.json --cdrs cdrs.tsv --balances balances.tsv
  product_round.py bills  --first-imsi N --count N --cdrs bills.tsv --period-start S --period-end S [--bills 100]

`run` makes the offerings in the product catalogue, orders one prepaid customer for each case, and charges it at the
CHF: 24-hour pass, price of one data network, price of one UPF, one allowance for data and minutes, 4G data over
Diameter Gy, data over Wi-Fi, MMS, edge services, nearby discovery, API calls. It talks to the CHF as the SMF, a P-GW,
the MMSC, the EES, the 5G DDNMF or the NEF does; no phone and no other NF takes part. The last three charge an account
of a business partner in real use; here a customer stands in for it.
Take IMSIs and numbers that no customer has. No NF needs new settings or a restart: the CHF reads the catalogue
again after `catalog_snapshot_refresh_interval_seconds` (--wait). An order repeated with the same IMSI changes
nothing, so a second run needs other IMSIs.

`check` compares every charge with the price worked out here by hand. cdrs.tsv, from Doris (mysql -N):
  SELECT subscriber_identifier, rating_group, IFNULL(reserved_cost, 0), operation
  FROM cdr WHERE operation IN ('Release', 'Event') AND subscriber_identifier IN (the IMSIs `run` prints)
balances.tsv, from PostgreSQL, is the one of check_charges.py.

`bills` makes the bill of the first --bills enterprise customers of the run that have a charge, and compares its amount
and its lines with their CDRs. bills.tsv, from Doris, for the same period:
  SELECT subscriber_identifier, COUNT(*), SUM(CAST(reserved_cost AS DECIMAL(27,9))) FROM cdr
  WHERE operation IN ('Release', 'Event') AND reserved_cost IS NOT NULL
  AND invocation_time_stamp >= S AND invocation_time_stamp < S GROUP BY subscriber_identifier

Exits with 1 when something differs. CERT_DIR, NRF_BASE, CHF_BASE, CATALOG_BASE and PROVISIONING_BASE as in the
other scripts here; CHF_DIAMETER (default 127.0.0.1:3868).
"""
import argparse
import collections
import datetime
import json
import os
import socket
import struct
import sys
import time

import roaming_sessions as rs
import seed_bundles as sb

START = 1000.0  # EUR per customer
TOLERANCE = 1e-5  # EUR
UPF_A, UPF_B = "00000000-0000-4000-8000-00000000a0a0", "00000000-0000-4000-8000-00000000b0b0"
DATA, VONR, MMS, EDGE, NEARBY, API = 1, 12, 6, 7, 8, 9  # the operator's own rating groups
HOUR = 3600


def price(name, rating_group, amount, unit, eur, scope=None, pooling=None):
    p = {"name": name, "rating_group": rating_group, "per": [amount, unit], "eur": eur}
    if scope:
        p["scope"] = scope
    body = sb.price_body("LAB product round", p)
    if pooling:
        body["prodSpecCharValueUse"].append({"id": "pool", "name": "unitPooling",
                                             "productSpecCharacteristicValue": [{"value": pooling}]})
    return body


# A scoped price stands before the general one of the same offering: the first that fits is taken.
OFFERINGS = {
    "24-hour pass": [price("24 hours", DATA, 1, "DAY", 2.4)],
    "one data network": [price("internet", DATA, 100, "MB", 1.0, {"dnnId": "internet"}),
                         price("other networks", DATA, 100, "MB", 2.0)],
    "one UPF": [price("UPF A", DATA, 100, "MB", 1.0, {"uPFID": UPF_A}), price("other UPFs", DATA, 100, "MB", 3.0)],
    "data and minutes": [price("5 GB", [DATA, VONR], 5, "GB", 10.0, pooling={"octetsPerSecond": 100000})],
    "4G data": [price("4G", DATA, 1, "GB", 3.0, {"protocol": "Gy"}), price("5G", DATA, 1, "GB", 9.0)],
    "Wi-Fi data": [price("Wi-Fi", DATA, 1, "GB", 0.5, {"ratType": ["WLAN", "TRUSTED_WLAN"]}), price("radio", DATA, 1, "GB", 2.0)],
    "MMS": [price("MMS", MMS, 100, "unit", 5.0)],
    "edge services": [price("discovery", EDGE, 1000, "unit", 20.0)],
    "nearby discovery": [price("discovery", NEARBY, 100, "unit", 3.0)],
    "API calls": [price("call", API, 1000, "unit", 4.0)],
}


def n40(usage, dnn="internet", upf=None, rat=None):
    """Create, Update and Release of one PDU session. usage: {rating group: {field: (at the Update, at the end)}}"""
    def session(api, supi):
        ref = None
        for sequence, action, want in ((1, "", 201), (2, "/update", 200), (3, "/release", 204)):
            units = []
            for rating_group, fields in usage.items():
                unit = {"ratingGroup": rating_group}
                if upf:
                    unit["uPFID"] = upf
                if sequence < 3:
                    unit["requestedUnit"] = {}
                if sequence > 1:
                    unit["usedUnitContainer"] = [dict(localSequenceNumber=sequence,
                                                      **{k: v[sequence - 2] for k, v in fields.items()})]
                units.append(unit)
            body = {"nfConsumerIdentification": {"nodeFunctionality": "SMF"}, "invocationTimeStamp": now(),
                    "invocationSequenceNumber": sequence, "subscriberIdentifier": supi, "multipleUnitUsage": units,
                    "pDUSessionChargingInformation": {"pduSessionInformation": {
                        "pduSessionID": 5, "dnnId": dnn, "hPlmnId": rs.HOME, "servingCNPlmnId": rs.HOME,
                        "networkSlicingInfo": {"sNSSAI": {"sst": 1, "sd": "000001"}}, **({"ratType": rat} if rat else {})}}}
            status, location, _ = api((ref or rs.SESSIONS) + action, body)
            if status != want:
                raise SystemExit("%s: HTTP %d to %s" % (supi, status, action or "create"))
            if sequence == 1:
                ref = location if location.startswith("http") else rs.CHF + location
    return session


def event(node, rating_group, units, information):
    """Paid at once, as the MMSC (TS 32.270), the EES (TS 32.257), the 5G DDNMF (TS 32.277) and the NEF (TS 32.254) do."""
    def send(api, supi):
        status, _, answer = api(rs.SESSIONS, {
            "nfConsumerIdentification": {"nodeFunctionality": node}, "invocationTimeStamp": now(),
            "invocationSequenceNumber": 1, "subscriberIdentifier": supi, "oneTimeEvent": True,
            "oneTimeEventType": "PEC", **information, "multipleUnitUsage": [{"ratingGroup": rating_group,
                "usedUnitContainer": [{"localSequenceNumber": 1, "serviceSpecificUnits": units}]}]})
        if status != 201:
            raise SystemExit("%s: HTTP %d %s" % (node, status, answer))
    return send


def mms(recipients):
    return event("MMS_Node", MMS, recipients, {"mMSChargingInformation": {"messageType": "submission"}})


def avp(code, data):
    if isinstance(data, int):
        data = struct.pack("!I", data)
    elif isinstance(data, str):
        data = data.encode()
    return struct.pack("!IB", code, 0x40) + (8 + len(data)).to_bytes(3, "big") + data + b"\0" * (-len(data) % 4)


def avps(data):
    out, at = {}, 0
    while at + 8 <= len(data):
        code, flags = struct.unpack_from("!IB", data, at)
        size, head = int.from_bytes(data[at + 5:at + 8], "big"), 12 if flags & 0x80 else 8
        out.setdefault(code, data[at + head:at + size])
        at += size + (-size % 4)
    return out


def gy(octets):
    """A P-GW's session: CCR-Initial, one CCR-Update for each amount but the last, CCR-Termination (RFC 8506)."""
    def exchange(sock, command, application, body):
        sock.sendall(b"\x01" + (20 + len(body)).to_bytes(3, "big") + b"\x80" + command.to_bytes(3, "big")
                     + struct.pack("!III", application, 1, 1) + body)
        head = sock.recv(20, socket.MSG_WAITALL)
        answer = avps(sock.recv(int.from_bytes(head[1:4], "big") - 20, socket.MSG_WAITALL))
        result = struct.unpack("!I", answer[268])[0]
        if result != 2001:
            raise SystemExit("4G data: the CHF answers %d" % result)
        return answer

    def session(_, supi):
        host, port = os.environ.get("CHF_DIAMETER", "127.0.0.1:3868").rsplit(":", 1)
        peer = avp(264, "pgw.product-round.example") + avp(296, "product-round.example")
        with socket.create_connection((host, int(port)), timeout=10) as sock:
            exchange(sock, 257, 0, peer)
            for number in range(len(octets) + 1):
                kind = 1 if number == 0 else 3 if number == len(octets) else 2
                units = avp(432, DATA) + (avp(437, b"") if kind < 3 else b"")
                if number:
                    units += avp(446, avp(421, struct.pack("!Q", octets[number - 1])))
                answer = exchange(sock, 272, 4, avp(263, "pgw;%s;1" % supi) + peer + avp(283, "5gc-r19.local")
                                  + avp(258, 4) + avp(461, "32251@3gpp.org") + avp(416, kind) + avp(415, number)
                                  + avp(443, avp(450, 1) + avp(444, supi.removeprefix("imsi-"))) + avp(30, "internet")
                                  + avp(456, units))
                if kind < 3 and 431 not in avps(answer.get(456, b"")):
                    raise SystemExit("4G data: no units granted")
    return session


MB = 1000000
# (case, offering, what the customer does, {rating group: EUR}); the amounts are worked out by hand.
CASES = [
    ("24-hour pass, 1 hour used", "24-hour pass", n40({DATA: {"time": (HOUR // 2, HOUR)}}), {DATA: 0.1}),
    ("24-hour pass, all 24 hours", "24-hour pass", n40({DATA: {"time": (12 * HOUR, 24 * HOUR)}}), {DATA: 2.4}),
    ("data network with its own price", "one data network", n40({DATA: {"totalVolume": (20 * MB, 50 * MB)}}), {DATA: 0.5}),
    ("another data network", "one data network", n40({DATA: {"totalVolume": (20 * MB, 50 * MB)}}, dnn="ims"), {DATA: 1.0}),
    ("UPF with its own price", "one UPF", n40({DATA: {"totalVolume": (20 * MB, 50 * MB)}}, upf=UPF_A), {DATA: 0.5}),
    ("another UPF", "one UPF", n40({DATA: {"totalVolume": (20 * MB, 50 * MB)}}, upf=UPF_B), {DATA: 1.5}),
    ("allowance for data and minutes: data", "data and minutes", n40({DATA: {"totalVolume": (400 * MB, 1000 * MB)}}),
     {DATA: 2.0}),
    # 600 s at 100,000 octets a second are 60 MB of the 5 GB.
    ("allowance for data and minutes: minutes", "data and minutes", n40({VONR: {"time": (300, 600)}}), {VONR: 0.12}),
    # A Gy session is settled on the sum of what its requests report.
    ("4G data over Diameter Gy", "4G data", gy([200 * MB, 300 * MB]), {DATA: 1.5}),
    ("the same offering on 5G", "4G data", n40({DATA: {"totalVolume": (200 * MB, 500 * MB)}}), {DATA: 4.5}),
    ("MMS to one phone", "MMS", mms(1), {MMS: 0.05}),
    ("MMS to three phones", "MMS", mms(3), {MMS: 0.15}),
    ("data over Wi-Fi", "Wi-Fi data", n40({DATA: {"totalVolume": (200 * MB, 500 * MB)}}, rat="TRUSTED_WLAN"), {DATA: 0.25}),
    ("the same offering on 5G radio", "Wi-Fi data", n40({DATA: {"totalVolume": (200 * MB, 500 * MB)}}, rat="NR"), {DATA: 1.0}),
    ("edge service found", "edge services", event("EES", EDGE, 1, {"directEdgeEnablingServiceChargingInformation": {
        "aPIName": "eees-easdiscovery", "aPIDirection": "INVOCATION"}}), {EDGE: 0.02}),
    ("phone nearby found", "nearby discovery", event("5G_DDNMF", NEARBY, 1, {"proSeChargingInformation": {
        "proseFunctionality": "DIRECT_DISCOVERY", "directDiscoveryModel": "MODEL_A", "proseEventType": "MATCH_REPORT",
        "announcingUeHplmnIdentifier": rs.HOME}}), {NEARBY: 0.03}),
    ("API call of a partner", "API calls", event("NEF", API, 1, {"nEFChargingInformation": {
        "aPIName": "3gpp-as-session-with-qos", "aPIDirection": "INVOCATION"}}), {API: 0.004}),
]


# Every row of the README's product table, with the cases above (round:), the bundles of the main run (bundle:) or the
# command that test it. test_product_round.py fails in CI when a row has none.
README_PRODUCTS = {
    "Slice- / UPF- / DNN-scoped bundle": ["bundle:business-slice", "round:one UPF", "round:one data network"],
    "Data bundle": ["bundle:data-10gb"],
    "Service-unit bundle": ["bundle:sms-1000"],
    "Prepaid / real-time balance": ["bundle:data-10gb", "bundle:combo"],
    "Tiered / fair-use throttling": ["bundle:speed-steps"],
    "Voice + data bundle": ["bundle:combo", "bundle:business-combo", "round:data and minutes"],
    "Roaming bundle": ["bundle:business-roaming"],
    "Time-based bundle": ["bundle:minutes-100", "round:24-hour pass"],
    "Shared / family / group bundle": ["bundle:family"],
    "Postpaid billing / invoicing": ["bundle:business-combo", "command:bills"],
    "4G data": ["round:4G data"],
    "Wi-Fi data": ["round:Wi-Fi data"],
    "MMS": ["round:MMS"],
    "Edge services": ["round:edge services"],
    "Nearby discovery": ["round:nearby discovery"],
    "API calls": ["round:API calls"],
}


def now():
    return datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def token(scope):
    return json.loads(rs.curl(*rs.tls(), "-d", "grant_type=client_credentials&nfInstanceId=%s&targetNfType=CHF&scope=%s"
                              % (rs.AF, scope), rs.NRF + "/oauth2/token"))["access_token"]


def api_with(bearer):
    def api(url, body):
        out = rs.curl(*rs.tls(), "--max-time", "30", "-H", "content-type: application/json", "-H", "@-", "-d",
                      json.dumps(body), "-w", "\n%{http_code} %header{location}", url,
                      stdin="authorization: Bearer " + bearer)
        text, _, last = out.rpartition("\n")
        status, _, location = last.partition(" ")
        return int(status), location, text
    return api


def cmd_run(args):
    ids = {}
    for name, prices in OFFERINGS.items():
        made = [{"id": sb.post(sb.CATALOG + "/productOfferingPrice", p)["id"]} for p in prices]
        ids[name] = sb.post(sb.CATALOG + "/productOffering", {
            "name": "LAB product round: " + name, "lifecycleStatus": "Active", "isSellable": True,
            "productOfferingPrice": made})["id"]
    expected = []
    for i, (case, offering, _, eur) in enumerate(CASES):
        supi = "imsi-%015d" % (args.first_imsi + i)
        # These customers never register, so their SIM has no real key.
        sb.post(sb.ORDERS, {"idempotencyKey": "round-" + supi, "supi": supi, "msisdn": str(args.first_msisdn + i),
                            "segment": "CONSUMER", "chargingMode": "PREPAID", "productOfferingId": ids[offering],
                            "individual": {"givenName": "Round", "familyName": case},
                            "initialBalance": {"usageType": "monetary", "unit": "EUR", "amount": START},
                            "sim": {"k": "0" * 32, "opc": "1" * 32}})
        expected.append({"supi": supi, "case": case, "eur": eur})
    with open(args.out, "w") as f:
        json.dump(expected, f, indent=1)
    print("%d offerings, %d customers; %d s for the CHF to read the catalogue" % (len(ids), len(CASES), args.wait))
    time.sleep(args.wait)
    api = api_with(rs.token())
    for (case, _, act, _), customer in zip(CASES, expected):
        act(api, customer["supi"])
        print("done %s %s" % (customer["supi"], case))
    return 0


def cmd_check(args):
    with open(args.expected) as f:
        expected = json.load(f)
    charged, have, wrong = collections.defaultdict(list), {}, 0
    with open(args.cdrs) as f:
        for line in f:
            supi, rating_group, cost, _ = line.rstrip("\n").split("\t")
            charged[supi].append((rating_group, float(cost)))
    with open(args.balances) as f:
        for line in f:
            bucket, remaining, reserved = line.rstrip("\n").split("\t")
            have[bucket] = (float(remaining), float(reserved or 0))
    for customer in expected:
        want = sorted(customer["eur"].items())
        got = sorted(charged[customer["supi"]])
        spent = sum(customer["eur"].values())
        remaining, reserved = have.get(customer["supi"], (float("nan"), 0.0))
        good = (len(got) == len(want) and all(g[0] == w[0] and abs(g[1] - w[1]) <= TOLERANCE for g, w in zip(got, want))
                and abs(remaining - (START - spent)) <= TOLERANCE and abs(reserved) <= TOLERANCE)
        wrong += not good
        print("%s %-42s charged %s, expected %s; EUR %.6f left, %.6f held"
              % ("ok   " if good else "WRONG", customer["case"], got, want, remaining, reserved))
    print("%d products and cases, %d wrong" % (len(expected), wrong))
    return 1 if wrong or not expected else 0


def cmd_bills(args):
    table = sb.bundle_table(sb.load_bundles(args.bundles))
    charged = {}
    with open(args.cdrs) as f:
        for line in f:
            supi, lines, eur = line.rstrip("\n").split("\t")
            charged[supi] = (int(lines), float(eur))
    business = ["imsi-%015d" % (args.first_imsi + i) for i in range(args.count)
                if table[i % 100]["segment"] == "ENTERPRISE"]
    chosen = [s for s in business if s in charged][:args.bills]
    rs.token()  # registers this client at the NRF
    api, wrong, total = api_with(token("internal-billing")), 0, 0.0
    for supi in chosen:
        status, _, text = api(rs.CHF + "/internal-billing/v1/runs", {
            "billingAccountId": "acc-" + supi, "billNo": "round-" + supi, "subscriberIdentifier": supi,
            "periodStart": args.period_start, "periodEnd": args.period_end})
        if status != 201:
            raise SystemExit("bill of %s: HTTP %d %s" % (supi, status, text[:300]))
        made = json.loads(text)
        due = made["customerBill"]["taxExcludedAmount"]
        lines = [i["taxExcludedAmount"]["value"] for i in made["appliedCustomerBillingRate"]]
        count, eur = charged[supi]
        total += due["value"]
        if (abs(due["value"] - eur) > TOLERANCE or due["unit"] != "EUR" or len(lines) != count
                or abs(sum(lines) - eur) > TOLERANCE):
            wrong += 1
            print("WRONG %s: bill EUR %.6f with %d lines, the CDRs say %.6f and %d" % (supi, due["value"], len(lines), eur, count))
    print("%d bills, EUR %.4f, %d wrong" % (len(chosen), total, wrong))
    return 1 if wrong or len(chosen) < args.bills else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(required=True)
    r = sub.add_parser("run")
    r.add_argument("--first-imsi", type=int, required=True)
    r.add_argument("--first-msisdn", type=int, required=True)
    r.add_argument("--out", required=True)
    r.add_argument("--wait", type=int, default=35, help="seconds until the CHF has the new offerings")
    r.set_defaults(run=cmd_run)
    c = sub.add_parser("check")
    for name in ("--expected", "--cdrs", "--balances"):
        c.add_argument(name, required=True)
    c.set_defaults(run=cmd_check)
    b = sub.add_parser("bills")
    b.add_argument("--bundles", default=sb.HERE + "/bundles.json")
    b.add_argument("--first-imsi", type=int, required=True)
    b.add_argument("--count", type=int, required=True)
    b.add_argument("--cdrs", required=True)
    b.add_argument("--period-start", required=True)
    b.add_argument("--period-end", required=True)
    b.add_argument("--bills", type=int, default=100)
    b.set_defaults(run=cmd_bills)
    args = parser.parse_args()
    return args.run(args)


if __name__ == "__main__":
    sys.exit(main())
