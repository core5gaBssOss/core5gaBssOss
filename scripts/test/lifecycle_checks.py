#!/usr/bin/env python3
"""ADR-0876: one customer's life, order by order. Called by lifecycle-in-containers.sh."""
import datetime
import json
import re
import subprocess
import sys
import time
import uuid
from decimal import Decimal

ID, DORIS, CERTS, BUILD, OUT, DN = sys.argv[1:7]
CORE, RAN, PG = f"{ID}-core", f"{ID}-ran", f"{ID}-pg-chf"
SUPI = "imsi-999700000000001"
CATALOG = "https://127.0.0.1:7785/tmf-api/productCatalogManagement/v4"
ORDERS = "https://127.0.0.1:7802/provisioning/v1/"
CHARGING = "https://127.0.0.1:7784/nchf-convergedcharging/v3/chargingdata"
failures = []


def check(what, got, want):
    ok = got == want
    print(f"{'ok  ' if ok else 'FAIL'} {what}: {got}" + ("" if ok else f", expected {want}"), flush=True)
    if not ok:
        failures.append(what)


def run(*cmd, ok=(0,)):
    done = subprocess.run(cmd, capture_output=True, text=True)
    if done.returncode not in ok:
        sys.exit(f"FAIL {' '.join(cmd[:8])}: {done.stdout[-300:]}{done.stderr[-300:]}")
    return done.stdout


def http(method, url, body=None, token=None, form=()):
    cmd = ["docker", "exec", CORE, "curl", "-sS", "--http2", "-X", method, "-w", "\n%{http_code}", "--cacert",
           f"{CERTS}/ca/ca.crt", "--cert", f"{CERTS}/smf/cert.pem", "--key", f"{CERTS}/smf/key.pem"]
    if token:
        cmd += ["-H", f"authorization: Bearer {token}"]
    if body is not None:
        cmd += ["-H", "content-type: application/json", "--data-raw", json.dumps(body)]
    for item in form:
        cmd += ["--data-urlencode", item]
    text, _, code = run(*cmd, url).rpartition("\n")
    return int(code), json.loads(text) if text.strip() else None


def sql(query):
    out = run("docker", "exec", PG, "psql", "-U", "postgres", "-h", "127.0.0.1", "-p", "5434", "-d", "charging",
              "-At", "-F", "|", "-c", query)
    return [line.split("|") for line in out.splitlines()]


def until(what, probe, seconds=30):
    end = time.time() + seconds
    while time.time() < end:
        value = probe()
        if value:
            return value
        time.sleep(0.2)
    print(f"FAIL {what}: not after {seconds} s", flush=True)
    failures.append(what)
    return None


def offering(name, eur, once=None, minutes=0):
    """5 MB for so much; a pass has a price that is paid once and a time."""
    code, price = http("POST", CATALOG + "/productOfferingPrice", {
        "name": name, "priceType": "usage", "lifecycleStatus": "Active",
        "unitOfMeasure": {"amount": 5, "units": "MB"}, "price": {"unit": "EUR", "value": eur},
        "prodSpecCharValueUse": [{"id": f"rg-{name}", "name": "ratingGroup",
                                  "productSpecCharacteristicValue": [{"value": 1}]}]})
    assert code == 201, price
    prices, term = [{"id": price["id"]}], {}
    if once is not None:
        code, paid_once = http("POST", CATALOG + "/productOfferingPrice", {
            "name": f"{name}, once", "priceType": "oneTime", "lifecycleStatus": "Active",
            "price": {"unit": "EUR", "value": once}})
        assert code == 201, paid_once
        prices.append({"id": paid_once["id"]})
        term = {"productOfferingTerm": [{"name": "duration", "duration": {"amount": minutes, "units": "minute"}}]}
    code, made = http("POST", CATALOG + "/productOffering", {
        "name": name, "lifecycleStatus": "Active", "isSellable": True, "productOfferingPrice": prices, **term})
    assert code == 201, made
    return made["id"]


def activate(key, offering_id, amount):
    return http("POST", ORDERS + "customerOrder", {
        "idempotencyKey": key, "supi": SUPI, "msisdn": "9715550001", "productOfferingId": offering_id,
        "individual": {"givenName": "Test", "familyName": "Phone"},
        "sim": {"k": "465B5CE8B199B49FAA5F0A2EE238A6BC", "opc": "CD63CB71954A9F4E48A5994E37A02BAF"},
        "initialBalance": {"unit": "EUR", "amount": amount}})


def change(key, action, **more):
    return http("POST", ORDERS + "customerChange", {"idempotencyKey": key, "supi": SUPI, "action": action, **more})


def log(name):
    with open(f"{OUT}/{name}.log", errors="replace") as f:
        return f.read()


def sessions():
    """How often the phone got a session, and the interface that it has now."""
    return re.findall(r"TUN interface\[(uesimtun\d+), [\d.]+\] is up", log("ue"))


def wait_session(after):
    return until("the phone has a session", lambda: sessions()[after:], 40)


def traffic():
    """100 pings of 1000 octets; how many are answered."""
    out = run("docker", "exec", RAN, "ping", "-q", "-s", "1000", "-c", "100", "-i", "0.01", "-W", "2", "-I",
              sessions()[-1], DN, ok=(0, 1, 2))
    return int((re.search(r"(\d+) received", out) or [0, 0])[1])


def releases():
    """(octets, cost) of the sessions that ended in this run, in order."""
    out = run("docker", "exec", DORIS, "mysql", "-h", "127.0.0.1", "-P", "9030", "-u", "root", "-N", "-B", "-e",
              "SELECT used_total_volume, CAST(COALESCE(reserved_cost, 0) AS DECIMAL(20,9)) FROM chf_cdr.cdr WHERE operation = "
              f"'Release' AND used_total_volume IS NOT NULL AND subscriber_identifier = '{SUPI}' AND CAST(SUBSTR(charging_data_ref, 5) AS BIGINT) >= {FIRST_REF} "
              "ORDER BY charging_data_ref")
    return [(int(a), Decimal(b)) for a, b in (line.split("\t") for line in out.splitlines())]


def ended(count):
    return until(f"{count} session(s) charged", lambda: releases()[count - 1:count], 20) or [(0, Decimal(0))]


def released_for_good(name):
    pings = subprocess.run(["docker", "exec", RAN, "ip", "-br", "link"], capture_output=True, text=True).stdout
    check(f"{name}: the phone has no data interface", "uesimtun" in pings, False)


def bucket():
    return tuple(Decimal(v) for v in sql("SELECT remaining_value_amount, COALESCE(reserved_value_amount, 0) FROM "
                                         f"balance_mgmt.bucket WHERE id = '{SUPI}'")[0])


def start_nf(name):
    run("docker", "exec", "-d", CORE, "sh", "-c", f"exec '{BUILD}/nfs/{name}/{name}' >> /out/{name}.log 2>&1")


smf_id = str(uuid.uuid4())
# The CHF numbers its sessions from its own start, in microseconds.
CHF_START = datetime.datetime.strptime(log("chf")[1:20] + "+0000", "%Y-%m-%d %H:%M:%S%z")
FIRST_REF = int(CHF_START.timestamp()) * 10**6
http("PUT", f"https://127.0.0.1:7777/nnrf-nfm/v1/nf-instances/{smf_id}",
     {"nfInstanceId": smf_id, "nfType": "SMF", "nfStatus": "REGISTERED", "ipv4Addresses": ["127.0.0.1"]})
TOKEN = http("POST", "https://127.0.0.1:7777/oauth2/token", form=[
    "grant_type=client_credentials", f"nfInstanceId={smf_id}", "nfType=SMF", "targetNfType=CHF",
    "scope=nchf-convergedcharging"])[1]["access_token"]


def charging_answer():
    """What the CHF tells an SMF that asks for units for this customer."""
    code, answer = http("POST", CHARGING, {
        "nfConsumerIdentification": {"nodeFunctionality": "SMF"}, "subscriberIdentifier": SUPI,
        "invocationTimeStamp": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "invocationSequenceNumber": 1, "multipleUnitUsage": [{"ratingGroup": 1, "requestedUnit": {}}]}, TOKEN)
    unit = answer["multipleUnitInformation"][0]
    return code, unit.get("resultCode"), "grantedUnit" in unit


basic, fast = offering("basic", 5), offering("fast", 20)  # 1 and 4 EUR per MB
minute_pass = offering("pass", 0, once=3, minutes=1)
time.sleep(2.5)  # the CHF reads the catalogue every second here

print("== activate")
code, made = activate("life-1", basic, 100)
check("activation", (code, made["status"]), (201, "completed"))
code, again = activate("life-1", basic, 100)
check("the same order again", (code, again["orderId"], bucket()), (201, made["orderId"], (Decimal(100), Decimal(0))))
check("a second activation of the customer", activate("life-1b", fast, 100)[0], 409)
run("docker", "exec", "-d", RAN, "sh", "-c", "exec /ransim/nr-gnb -c /out/gnb.yaml > /out/gnb.log 2>&1")
until("gNB", lambda: "NG Setup procedure is successful" in log("gnb"))
run("docker", "exec", "-d", RAN, "sh", "-c", "exec /ransim/nr-ue -c /out/ue.yaml > /out/ue.log 2>&1")
wait_session(0)
check("pings answered", traffic(), 100)

print("== change the product")
n = len(sessions())
code, _ = change("life-2", "modify", productOfferingId=fast)
began = time.time()
check("change", code, 200)
wait_session(n)
print(f"     back after {time.time() - began:.1f} s")
octets, cost = ended(1)[0]
check("the session until then, at the old price", (octets >= 205_600, cost), (True, Decimal(octets) / 10**6))
check("pings answered", traffic(), 100)
n = len(sessions())
check("the same order again", change("life-2", "modify", productOfferingId=fast)[0], 200)
check("the key for something else", change("life-2", "suspend")[0], 409)
time.sleep(3)
check("no session was disturbed by it", (len(sessions()), len(releases())), (n, 1))

print("== suspend")
refused = log("smf").count("PDU SESSION REFUSED")
code, _ = change("life-3", "suspend", reason="unpaid bill")
check("suspend", code, 200)
octets, cost = ended(2)[0]
check("the session until then, at the new price", (octets >= 205_600, cost), (True, Decimal(octets) * 4 / 10**6))
time.sleep(3)
released_for_good("suspended")
run("docker", "exec", RAN, "/ransim/nr-cli", SUPI, "-e", "ps-establish IPv4 --sst 1 --sd 1 --dnn internet", ok=(0, 1))
until("the phone's request is refused", lambda: log("smf").count("PDU SESSION REFUSED") > refused, 15)
check("with 5GSM cause #8", "(5GSM cause #8)" in log("smf"), True)
check("the CHF", charging_answer(), (201, "END_USER_SERVICE_DENIED", False))
check("suspend again, same order", change("life-3", "suspend", reason="unpaid bill")[0], 200)
check("suspend again, another order", change("life-3b", "suspend")[0], 409)

print("== resume")
n = len(sessions())
check("resume", change("life-4", "resume")[0], 200)
end = time.time() + 12  # the phone tries again by itself; one that does not is told to
while time.time() < end and len(sessions()) == n:
    time.sleep(0.2)
if len(sessions()) == n:
    run("docker", "exec", RAN, "/ransim/nr-cli", SUPI, "-e", "ps-establish IPv4 --sst 1 --sd 1 --dnn internet")
wait_session(n)
check("pings answered", traffic(), 100)

print("== a pass for one minute, which ends while the phone uses data (ADR-0986)")
n = len(sessions())
before = sum(bucket())  # what the open session holds is still the customer's
bought = time.time()
check("the pass", change("life-pass", "buy", productOfferingId=minute_pass)[0], 200)
wait_session(n)
octets, cost = ended(3)[0]
check("the session until then, at the customer's own price", (octets >= 205_600, cost), (True, Decimal(octets) * 4 / 10**6))
check("the pass is paid once", before - sum(bucket()) - cost, Decimal(3))
check("the same order again", (change("life-pass", "buy", productOfferingId=minute_pass)[0], before - sum(bucket()) - cost), (200, Decimal(3)))
n = len(sessions())
check("pings answered", traffic(), 100)
use = subprocess.Popen(["docker", "exec", RAN, "ping", "-q", "-s", "1000", "-i", "0.1", "-w", "90", "-I", sessions()[-1], DN],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
octets, cost = (until("the session ends with the pass", lambda: releases()[3:4], 90) or [(0, Decimal(-1))])[0]
after = time.time() - bought
print(f"     ended {after:.1f} s after the order")
check("not before its end, and at most 15 s after it", 59 <= after <= 75, True)
check("its data cost nothing more", (octets >= 205_600, cost), (True, Decimal(0)))
wait_session(n)
use.kill()
check("pings answered", traffic(), 100)

print("== end, while the UDR is away")
run("docker", "exec", CORE, "sh", "-c", "kill $(pidof udr)")
time.sleep(1)
code, answer = change("life-5", "terminate")
check("the order says what is missing", (code, [t["status"] for t in answer["provisioningTasks"]]), (502, ["done", "failed"]))
check("the CHF grants nothing already", charging_answer(), (201, "END_USER_SERVICE_DENIED", False))
start_nf("udr")
until("UDR", lambda: log("udr").count("registered with NRF") >= 2)
code, answer = change("life-5", "terminate")
check("the same order finishes it", (code, answer["status"]), (200, "completed"))
octets, cost = ended(5)[0]
check("the last session, at its price", (octets >= 205_600, cost), (True, Decimal(octets) * 4 / 10**6))
time.sleep(3)
released_for_good("ended")
check("a change of an ended customer", change("life-5b", "resume")[0], 409)
run("docker", "exec", RAN, "sh", "-c", "kill $(pidof nr-ue)")
time.sleep(1)
run("docker", "exec", "-d", RAN, "sh", "-c", "exec /ransim/nr-ue -c /out/ue.yaml > /out/ue-ended.log 2>&1")
time.sleep(6)
check("the phone can register", "Initial Registration is successful" in log("ue-ended"), False)
run("docker", "exec", RAN, "sh", "-c", "kill $(pidof nr-ue)")

print("== the customer comes back")
left, held = bucket()
paid = sum(c for _, c in releases())
check("balance: only the sessions and the pass were paid", (left, held), (Decimal(100) - paid - 3, Decimal(0)))
check("the first order again", activate("life-1", basic, 100)[0], 409)
check("activation with a new order", activate("life-6", basic, 10)[0], 201)
check("balance", bucket()[0], left + 10)
run("docker", "exec", "-d", RAN, "sh", "-c", "exec /ransim/nr-ue -c /out/ue.yaml > /out/ue.log 2>&1")
wait_session(0)
check("pings answered", traffic(), 100)
statuses = sql("SELECT from_status, to_status FROM subscriber_mgmt.subscriber_lifecycle_event ORDER BY id")
check("history", ["-".join(s) for s in statuses],
      ["-active", "active-active", "active-suspended", "suspended-active", "active-active", "active-terminated", "terminated-active"])

if failures:
    sys.exit(f"FAIL: {len(failures)} check(s)")
