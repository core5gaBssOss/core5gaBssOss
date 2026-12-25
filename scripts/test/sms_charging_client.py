#!/usr/bin/env python3
"""Charges SMS as the SMSF does (ADR-0848, ADR-0862): sms_charging_client.py <certs> <first IMSI> <subscribers> <SMS> <seconds>.

Runs beside the core. Each SMS is an Initial and a Release with a key each; a request without an answer is sent again with its
key until there is one. Every fifth request loses its answer: this client hangs up first. Every fourth SMS is not delivered.
Prints the SMS that were delivered, for each subscriber.
"""
import collections
import datetime
import json
import subprocess
import sys
import threading
import time

CERTS, FIRST, SUBSCRIBERS, COUNT, SECONDS = sys.argv[1], int(sys.argv[2]), *map(int, sys.argv[3:6])
CHARGING = "https://127.0.0.1:7784/nchf-convergedcharging/v3/chargingdata"
lost = repeated = 0


def new_uuid():  # the test image's Python has no uuid module
    with open("/proc/sys/kernel/random/uuid") as f:
        return f.read().strip()


SMSF = new_uuid()


def curl(url, body=None, headers=(), seconds=3.0, form=(), method="POST"):
    cmd = ["curl", "-s", "--http2", "-i", "-m", str(seconds), "-X", method, "--cacert", f"{CERTS}/ca/ca.crt", "--cert",
           f"{CERTS}/smsf/cert.pem", "--key", f"{CERTS}/smsf/key.pem"]
    for h in headers:
        cmd += ["-H", h]
    if body is not None:
        cmd += ["-H", "content-type: application/json", "--data-raw", json.dumps(body)]
    for item in form:
        cmd += ["--data-urlencode", item]
    done = subprocess.run(cmd + [url], capture_output=True, text=True)
    if done.returncode or not done.stdout:
        return None
    head, _, text = done.stdout.replace("\r\n", "\n").partition("\n\n")
    lines = head.split("\n")
    return int(lines[0].split()[1]), {k.lower(): v.strip() for k, _, v in (x.partition(":") for x in lines[1:])}, text


code, _, text = curl(f"https://127.0.0.1:7777/nnrf-nfm/v1/nf-instances/{SMSF}", {
    "nfInstanceId": SMSF, "nfType": "SMSF", "nfStatus": "REGISTERED", "ipv4Addresses": ["127.0.0.1"]}, method="PUT")
assert code == 201, text
code, _, text = curl("https://127.0.0.1:7777/oauth2/token", form=[
    "grant_type=client_credentials", f"nfInstanceId={SMSF}", "nfType=SMSF", "targetNfType=CHF", "scope=nchf-convergedcharging"])
assert code == 200, text
TOKEN = json.loads(text)["access_token"]


def until_answered(url, body, wanted, hang_up):
    global lost, repeated
    key = f"3gpp-sbi-request-info: idempotency-key={new_uuid()}"
    if hang_up:
        lost += curl(url, body, [f"authorization: Bearer {TOKEN}", key], 0.02) is None
    end = time.time() + 60
    while time.time() < end:
        got = curl(url, body, [f"authorization: Bearer {TOKEN}", key])
        if got and got[0] == wanted:
            return got
        if got and got[0] < 500:
            raise RuntimeError(f"{url}: {got[0]} {got[2]}")
        repeated += 1
        time.sleep(0.3)
    raise RuntimeError(f"{url}: no answer for 60 s, the last was {got}")


def sms(n):
    time.sleep(10 * SECONDS / COUNT)
    supi, delivered = f"imsi-{FIRST + n % SUBSCRIBERS}", n % 4 != 0

    def body(sequence, info):
        return {"subscriberIdentifier": supi, "nfConsumerIdentification": {"nodeFunctionality": "SMSF", "nFName": SMSF},
                "invocationTimeStamp": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
                "invocationSequenceNumber": sequence,
                "sMSChargingInformation": {"sMMessageType": "SUBMISSION", "messageReference": str(n % 256), **info}}

    _, heads, _ = until_answered(CHARGING, body(1, {}), 201, n % 5 == 0)
    url = heads["location"] if heads["location"].startswith("http") else "https://127.0.0.1:7784" + heads["location"]
    until_answered(CHARGING + "/" + url.rsplit("/", 1)[1] + "/release", body(2, {} if delivered else {"sMSresult": 38}), 204,
                   n % 5 == 1)
    return supi, delivered


began, results, following, one = time.time(), [], iter(range(COUNT)), threading.Lock()


def work():
    while True:
        with one:
            n = next(following, None)
        if n is None:
            return
        done = sms(n)
        with one:
            results.append(done)


workers = [threading.Thread(target=work) for _ in range(10)]
for w in workers:
    w.start()
for w in workers:
    w.join()
if len(results) != COUNT: # a worker ended with the reason on stderr
    sys.exit(1)
print(json.dumps({"delivered": collections.Counter(s for s, d in results if d), "sms": COUNT, "answers_lost": lost,
                  "requests_repeated": repeated, "seconds": round(time.time() - began, 1)}))
