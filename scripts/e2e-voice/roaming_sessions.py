#!/usr/bin/env python3
"""ADR-0857: roaming data sessions of a load run, straight to the CHF over Nchf (N40).

  roaming_sessions.py --first-imsi N --count N [--limit N] [--octets N]

UERANSIM has no visited network, so nothing else in a run roams. This gives each customer of the bundles with a
roaming price one session (Create, Update, Release) served by PLMN 001-01, and prints the answers. It tests the
CHF's roaming price and the CDR's roaming mark; no SMF, UPF or phone is involved. Needs CERT_DIR (default certs).
"""
import argparse
import collections
import datetime
import json
import os
import subprocess
import sys

import seed_bundles as sb

NRF = os.environ.get("NRF_BASE", "https://127.0.0.1:7777")
CHF = os.environ.get("CHF_BASE", "https://127.0.0.1:7784")
SESSIONS = CHF + "/nchf-convergedcharging/v3/chargingdata"
AF = "00000000-0000-4000-8000-000000000859"
HOME, VISITED = {"mcc": "999", "mnc": "70"}, {"mcc": "001", "mnc": "01"}


def tls():
    certs = os.environ.get("CERT_DIR", "certs")
    return ["--cacert", certs + "/ca/ca.crt", "--cert", certs + "/af/cert.pem", "--key", certs + "/af/key.pem"]


def curl(*args, stdin=None):
    out = subprocess.run(["curl", "-sS", *args], input=stdin, capture_output=True, text=True)
    if out.returncode != 0 and not out.stdout:
        raise SystemExit("curl: " + out.stderr.strip())
    return out.stdout


def token():
    profile = {"nfInstanceId": AF, "nfType": "AF", "nfStatus": "REGISTERED", "ipv4Addresses": ["127.0.0.1"]}
    curl(*tls(), "-X", "PUT", "-H", "content-type: application/json", "-d", json.dumps(profile),
         NRF + "/nnrf-nfm/v1/nf-instances/" + AF)
    answer = json.loads(curl(*tls(), "-d", "grant_type=client_credentials&nfInstanceId=%s&targetNfType=CHF"
                             "&scope=nchf-convergedcharging" % AF, NRF + "/oauth2/token"))
    if "access_token" not in answer:
        raise SystemExit("no token for the CHF: %s" % answer)
    return answer["access_token"]


def roaming_customers(table, count):
    keys = {b["key"] for b in table if any(p.get("scope", {}).get("roaming") for p in b["prices"])}
    return [i for i in range(count) if table[i % 100]["key"] in keys]


def request(supi, sequence, octets):
    usage = {"ratingGroup": 1}
    if sequence < 3:
        usage["requestedUnit"] = {}
    if sequence > 1:
        usage["usedUnitContainer"] = [{"localSequenceNumber": sequence, "totalVolume": octets}]
    session = {"pduSessionID": 5, "dnnId": "internet", "networkSlicingInfo": {"sNSSAI": {"sst": 1, "sd": "000001"}},
               "hPlmnId": HOME, "servingCNPlmnId": VISITED}
    now = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    return {"nfConsumerIdentification": {"nodeFunctionality": "SMF"}, "invocationTimeStamp": now,
            "invocationSequenceNumber": sequence, "subscriberIdentifier": supi,
            "pDUSessionChargingInformation": {"pduSessionInformation": session}, "multipleUnitUsage": [usage]}


def send(bearer, requests):
    """{customer: (url, body)} -> {customer: (HTTP status, Location)}"""
    options = tls()
    blocks = ["\n".join(["url = " + sb.quoted(url), 'header = "content-type: application/json"',
                         "header = " + sb.quoted("authorization: Bearer " + bearer),
                         "data-binary = " + sb.quoted(json.dumps(body)), 'output = "/dev/null"',
                         'write-out = "%d %%{http_code} %%header{location}\\n"' % i]
                        + ["%s = %s" % (options[k][2:], sb.quoted(options[k + 1])) for k in (0, 2, 4)])
              for i, (url, body) in requests.items()]
    answers = {}
    for line in curl("--parallel", "--parallel-max", "16", "--max-time", "30", "-K", "-",
                     stdin="\nnext\n".join(blocks)).splitlines():
        fields = line.split()
        answers[int(fields[0])] = (fields[1], fields[2] if len(fields) > 2 else "")
    return answers


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bundles", default=sb.HERE + "/bundles.json")
    parser.add_argument("--first-imsi", type=int, required=True)
    parser.add_argument("--count", type=int, required=True, help="customers of the run")
    parser.add_argument("--limit", type=int, default=500, help="at most this many sessions")
    parser.add_argument("--octets", type=int, default=5000000)
    args = parser.parse_args()
    customers = roaming_customers(sb.bundle_table(sb.load_bundles(args.bundles)), args.count)[:args.limit]
    supi = {i: "imsi-%015d" % (args.first_imsi + i) for i in customers}
    bearer, url, failed = token(), {i: SESSIONS for i in customers}, 0
    for sequence, action, want in ((1, "", "201"), (2, "/update", "200"), (3, "/release", "204")):
        octets = args.octets // 2 if sequence == 2 else args.octets  # a Release has the total of the session
        answers = send(bearer, {i: (url[i] + action, request(supi[i], sequence, octets)) for i in url})
        print("%-8s %s" % (action.strip("/") or "create", dict(collections.Counter(a[0] for a in answers.values()))))
        good = {i: a[1] for i, a in answers.items() if a[0] == want}
        failed += len(url) - len(good)
        if sequence == 1:
            url = {i: at if at.startswith("http") else CHF + at for i, at in good.items()}
        else:
            url = {i: url[i] for i in good}
    print("%d roaming sessions, %d failed" % (len(customers), failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
