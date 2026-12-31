#!/usr/bin/env python3
"""ADR-0867: the ledger, the charging records and the bill say the same amount, to the last decimal.

Two customers on one DNN with their own products, prepaid. Called by billing-in-containers.sh. In a test
cluster of scripts/helm/install.sh (ADR-1031): KUBECONFIG=... scripts/test/billing_checks.py kubernetes [namespace]
"""
import atexit
import datetime
import json
import pathlib
import re
import subprocess
import sys
import time
import uuid
from decimal import Decimal

KUBERNETES = sys.argv[1] == "kubernetes"
if KUBERNETES:
    NAMESPACE = sys.argv[2] if len(sys.argv) > 2 else "5gc"
    CERTS = pathlib.Path(__file__).resolve().parents[2] / "certs"
    # The first PostgreSQL server that is not a standby.
    PG = next(p for p in ("postgres-chf-0", "postgres-chf-2-0") if subprocess.run(
        ["kubectl", "-n", NAMESPACE, "exec", p, "--", "psql", "-U", "postgres", "-Atc", "SELECT pg_is_in_recovery()"],
        capture_output=True, text=True).stdout.strip() == "f")
    DORIS = "doris-0"
else:
    CORE, PG, DORIS, CERTS = sys.argv[1:5]
CHF = "https://127.0.0.1:7784"
CHARGING = CHF + "/nchf-convergedcharging/v3/chargingdata"
CATALOG = "https://127.0.0.1:7785/tmf-api/productCatalogManagement/v4"
RUN = str(int(time.time()))[-9:]
failures = []
# How long until the CHF has read a changed catalogue: every second in the test with containers, every 30 by its own settings.
CATALOGUE = 35 if KUBERNETES else 2.5


def check(what, got, want):
    ok = got == want
    print(f"{'ok  ' if ok else 'FAIL'} {what}: {got}" + ("" if ok else f", expected {want}"))
    if not ok:
        failures.append(what)


def exec_in(where):
    return ["kubectl", "-n", NAMESPACE, "exec", where, "--"] if KUBERNETES else ["docker", "exec", where]


ways = {}


def way_to(url):
    """The address of a node in the cluster, through a port of this machine."""
    port = int(url.split(":")[2].split("/")[0])
    if port not in ways:
        node = {7777: "nrf", 7784: "chf", 7785: "product-catalog", 7802: "provisioning"}[port]
        way = subprocess.Popen(["kubectl", "-n", NAMESPACE, "port-forward", f"service/{node}", f":{port}"],
                               stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
        atexit.register(way.kill)
        ways[port] = re.search(r":(\d+) ->", way.stdout.readline())[1]
    return url.replace(f":{port}", f":{ways[port]}", 1)


def http(method, url, body=None, token=None, headers=(), form=None):
    if KUBERNETES:
        url = way_to(url)
    cmd = [*([] if KUBERNETES else exec_in(CORE)), "curl", "-sS", "--http2", "-i", "-X", method, "--cacert", f"{CERTS}/ca/ca.crt",
           "--cert", f"{CERTS}/smf/cert.pem", "--key", f"{CERTS}/smf/key.pem"]
    if token:
        cmd += ["-H", f"authorization: Bearer {token}"]
    for h in headers:
        cmd += ["-H", h]
    if body is not None:
        if not any(h.startswith("content-type") for h in headers):
            cmd += ["-H", "content-type: application/json"]
        cmd += ["--data-raw", json.dumps(body)]
    for item in form or ():
        cmd += ["--data-urlencode", item]
    raw = run(cmd + [url])
    head, _, text = raw.replace("\r\n", "\n").partition("\n\n")
    lines = head.split("\n")
    heads = {k.lower(): v.strip() for k, _, v in (line.partition(":") for line in lines[1:])}
    return int(lines[0].split()[1]), heads, json.loads(text) if text.strip() else None


def run(cmd):
    done = subprocess.run(cmd, capture_output=True, text=True)
    if done.returncode:
        sys.exit(f"{' '.join(cmd[:6])}: {done.stderr}")
    return done.stdout


def sql(query):
    out = run(exec_in(PG) + ["psql", "-U", "postgres", *([] if KUBERNETES else ["-h", "127.0.0.1", "-p", "5434"]), "-d",
                            "charging", "-At", "-F", "|", "-c", query])
    return [line.split("|") for line in out.splitlines()]


def cdrs(query):
    out = run(exec_in(DORIS) + ["mysql", "-h", "127.0.0.1", "-P", "9030", "-u", "root", "-N", "-B",
                          "-e", query])
    return [line.split("\t") for line in out.splitlines()]


SMF_ID = str(uuid.uuid4())
code, _, answer = http("PUT", f"https://127.0.0.1:7777/nnrf-nfm/v1/nf-instances/{SMF_ID}",
                       {"nfInstanceId": SMF_ID, "nfType": "SMF", "nfStatus": "REGISTERED", "ipv4Addresses": ["127.0.0.1"]})
assert code == 201, answer


def token(scope, target):
    code, _, answer = http("POST", "https://127.0.0.1:7777/oauth2/token", form=[
        "grant_type=client_credentials", f"nfInstanceId={SMF_ID}", "nfType=SMF", f"targetNfType={target}",
        f"scope={scope}"])
    assert code == 200, answer
    return answer["access_token"]


TOKEN = token("nchf-convergedcharging", "CHF")
BILLING = token("internal-billing", "CHF")
ADMIN = token("chf-admin", "CHF")


def offering(name, eur, megabytes):
    code, _, price = http("POST", CATALOG + "/productOfferingPrice", {
        "name": f"{name} data", "priceType": "usage", "lifecycleStatus": "Active",
        "unitOfMeasure": {"amount": megabytes, "units": "MB"}, "price": {"unit": "EUR", "value": eur},
        "prodSpecCharValueUse": [{"id": f"rg-{name}", "name": "ratingGroup",
                                  "productSpecCharacteristicValue": [{"value": 1}]}]})
    assert code == 201, price
    code, _, made = http("POST", CATALOG + "/productOffering", {
        "name": name, "lifecycleStatus": "Active", "isSellable": True, "productOfferingPrice": [{"id": price["id"]}]})
    assert code == 201, made
    return made["id"], price["id"]


def customer(number, offering_id, segment):
    supi = f"imsi-99970{number}{RUN}"
    code, _, made = http("POST", "https://127.0.0.1:7802/provisioning/v1/customerOrder", {
        "idempotencyKey": supi, "supi": supi, "segment": segment, "chargingMode": "PREPAID",
        "productOfferingId": offering_id, "individual": {"givenName": "Test", "familyName": segment},
        "sim": {"k": "0" * 32, "opc": "1" * 32}, "initialBalance": {"unit": "EUR", "amount": 100}})
    assert code == 201, made
    return supi


def request(supi, sequence, used=None):
    usage = {"ratingGroup": 1}
    if used is not None:
        usage["usedUnitContainer"] = [{"localSequenceNumber": sequence, "totalVolume": used}]
    else:
        usage["requestedUnit"] = {}
    return {"nfConsumerIdentification": {"nodeFunctionality": "SMF"}, "subscriberIdentifier": supi,
            "invocationTimeStamp": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
            "invocationSequenceNumber": sequence, "multipleUnitUsage": [usage],
            "pDUSessionChargingInformation": {"pduSessionInformation": {
                "pduSessionID": 5, "dnnId": "internet", "hPlmnId": {"mcc": "999", "mnc": "70"},
                "servingCNPlmnId": {"mcc": "999", "mnc": "70"}}}}


def bucket(supi):
    rows = sql(f"SELECT remaining_value_amount, COALESCE(reserved_value_amount, 0) FROM balance_mgmt.bucket WHERE id = '{supi}'")
    return tuple(Decimal(v) for v in rows[0])


def session(name, supi, used, cost, held):
    """One session; returns its ChargingDataRef. `held` is what the first grant reserves."""
    before, _ = bucket(supi)
    code, heads, answer = http("POST", CHARGING, request(supi, 1), TOKEN)
    assert code == 201, answer
    ref = heads["location"].rsplit("/", 1)[1]
    check(f"{name}: held during the session", bucket(supi)[1], held)
    release = request(supi, 2, used)
    key = f"3gpp-sbi-request-info: idempotency-key={uuid.uuid4()}"
    check(f"{name}: release", http("POST", f"{CHARGING}/{ref}/release", release, TOKEN, [key])[0], 204)
    settled = bucket(supi)
    check(f"{name}: balance used", before - settled[0], cost)
    check(f"{name}: still held", settled[1], Decimal(0))
    check(f"{name}: the same release again", http("POST", f"{CHARGING}/{ref}/release", release, TOKEN, [key])[0], 204)
    check(f"{name}: a release of the ended session", http("POST", f"{CHARGING}/{ref}/release", release, TOKEN)[0], 404)
    check(f"{name}: balance after both", bucket(supi), settled)
    ledger = sql(f"SELECT COALESCE(SUM(-amount_value), 0), COUNT(*) FROM balance_mgmt.adjust_balance WHERE bucket_id = '{supi}' AND description LIKE '%Release {ref} (commit)'")
    check(f"{name}: ledger entries for the session", (abs(Decimal(ledger[0][0])), ledger[0][1]), (cost, "1"))
    for _ in range(50):
        rows = cdrs(f"SELECT CAST(reserved_cost AS DECIMAL(20,9)), reserved_cost_currency, used_total_volume FROM chf_cdr.cdr WHERE charging_data_ref = '{ref}' AND subscriber_identifier = '{supi}' AND operation = 'Release'")
        if rows:
            break
        time.sleep(0.2)
    check(f"{name}: final charging record", [tuple(r) for r in rows], [(f"{cost:.9f}", "EUR", str(used))])
    return ref


def bill(name, supi, cost):
    code, _, made = http("POST", CHF + "/internal-billing/v1/runs", {
        "billingAccountId": f"acc-{supi}", "billNo": f"bill-{supi}", "subscriberIdentifier": supi,
        "periodStart": "2020-01-01 00:00:00", "periodEnd": "2100-01-01 00:00:00"}, BILLING)
    assert code == 201, made
    due = made["customerBill"]["taxExcludedAmount"]
    check(f"{name}: bill", (Decimal(str(due["value"])), due["unit"]), (cost, "EUR"))
    lines = [Decimal(str(i["taxExcludedAmount"]["value"])) for i in made["appliedCustomerBillingRate"]]
    check(f"{name}: bill lines add up", sum(lines), cost)


consumer_offer, consumer_price = offering(f"consumer-{RUN}", 5, 5)
enterprise_offer, _ = offering(f"enterprise-{RUN}", 2, 10)
time.sleep(CATALOGUE)
alice = customer(1, consumer_offer, "CONSUMER")
acme = customer(2, enterprise_offer, "ENTERPRISE")

session("reserve 5, use 1", alice, 1_000_000, Decimal(1), Decimal(5))
first = session("consumer, odd volume", alice, 1_234_567, Decimal("1.234567"), Decimal(5))
session("enterprise, same volume and DNN", acme, 1_234_567, Decimal("0.246913"), Decimal(2))


def calculated_again(name, ref, cost):
    code, _, answer = http("GET", f"{CHF}/chf-admin/v1/charges/{ref}", token=ADMIN)
    assert code == 200, answer
    again = answer["calculatedAgain"]
    check(f"{name}: charge calculated again", (Decimal(str(again["amountAgain"])), again["agrees"]), (cost, True))


calculated_again("before the price change", first, Decimal("1.234567"))
# The catalogue has no PATCH yet, so the price is changed in its table.
sql(f"UPDATE product_catalog.product_offering_price SET price_value = 10 WHERE id = '{consumer_price}'")
_, _, price = http("GET", f"{CATALOG}/productOfferingPrice/{consumer_price}")
check("price doubled in the catalogue", price["price"]["value"], 10)
time.sleep(CATALOGUE)
session("consumer, new price", alice, 1_234_567, Decimal("2.469134"), Decimal(10))
calculated_again("after the price change", first, Decimal("1.234567"))

bill("consumer", alice, Decimal("4.703701"))
bill("enterprise", acme, Decimal("0.246913"))

if failures:
    sys.exit(f"FAIL: {len(failures)} check(s)")
