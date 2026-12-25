"""The balance, the charging records and the bill of a customer, for the tests that compare them (ADR-0890)."""
import json
import subprocess
import sys
import time
from decimal import Decimal

NF = "99999999-0000-4000-8000-0000000000aa"
failures = []


def check(what, ok, detail):
    print(f"{'ok  ' if ok else 'FAIL'} {what}: {detail}")
    if not ok:
        failures.append(what)


def finish():
    if failures:
        sys.exit(f"FAIL: {len(failures)} check(s)")


def run(cmd):
    done = subprocess.run(cmd, capture_output=True, text=True)
    if done.returncode:
        sys.exit(f"FAIL: {' '.join(cmd[:6])}: {done.stderr}")
    return done.stdout


class Ledger:
    def __init__(self, core, postgres, doris, certs, since):
        self.core, self.postgres, self.doris, self.certs, self.since = core, postgres, doris, certs, since
        self.token = None

    def records(self, *supis):
        """(supi, ChargingDataRef, operation, node, rating group, octets used or -1, cost)"""
        names = ", ".join(f"'{s}'" for s in supis)
        out = run(["docker", "exec", self.doris, "mysql", "-h", "127.0.0.1", "-P", "9030", "-u", "root", "-N", "-B", "-e",
                   "SELECT subscriber_identifier, charging_data_ref, operation, nf_consumer_node_functionality, rating_group,"
                   " COALESCE(used_total_volume, -1), CAST(COALESCE(reserved_cost, 0) AS DECIMAL(20,9)) FROM chf_cdr.cdr"
                   f" WHERE recorded_at >= '{self.since}' AND subscriber_identifier IN ({names})"])
        return [(s, ref, op, nf, int(rg) if rg != "NULL" else None, int(used), Decimal(cost))
                for s, ref, op, nf, rg, used, cost in (line.split("\t") for line in out.splitlines())]

    def balance(self, supi):
        """What is left, and what is held."""
        row = run(["docker", "exec", self.postgres, "psql", "-U", "postgres", "-h", "127.0.0.1", "-p", "5434", "-d", "charging",
                   "-At", "-F", "|", "-c", "SELECT remaining_value_amount, COALESCE(reserved_value_amount, 0)"
                   f" FROM balance_mgmt.bucket WHERE id = '{supi}'"])
        return tuple(Decimal(v) for v in row.split("|"))

    def http(self, method, url, body=None, token=None, form=()):
        cmd = ["docker", "exec", self.core, "curl", "-sS", "--http2", "-X", method, "-w", "\n%{http_code}",
               "--cacert", f"{self.certs}/ca/ca.crt", "--cert", f"{self.certs}/smf/cert.pem", "--key", f"{self.certs}/smf/key.pem"]
        if token:
            cmd += ["-H", f"authorization: Bearer {token}"]
        if body is not None:
            cmd += ["-H", "content-type: application/json", "--data-raw", json.dumps(body)]
        for item in form:
            cmd += ["--data-urlencode", item]
        text, _, code = run(cmd + [url]).rpartition("\n")
        return int(code), json.loads(text) if text.strip() else None

    def bill(self, supi):
        if self.token is None:
            self.http("PUT", f"https://127.0.0.1:7777/nnrf-nfm/v1/nf-instances/{NF}",
                      {"nfInstanceId": NF, "nfType": "SMF", "nfStatus": "REGISTERED", "ipv4Addresses": ["127.0.0.1"]})
            self.token = self.http("POST", "https://127.0.0.1:7777/oauth2/token", form=[
                "grant_type=client_credentials", f"nfInstanceId={NF}", "nfType=SMF", "targetNfType=CHF",
                "scope=internal-billing"])[1]["access_token"]
        code, made = self.http("POST", "https://127.0.0.1:7784/internal-billing/v1/runs", {
            "billingAccountId": f"acc-{supi}", "billNo": f"bill-{supi}-{int(time.time())}", "subscriberIdentifier": supi,
            "periodStart": self.since, "periodEnd": "2100-01-01 00:00:00"}, self.token)
        return Decimal(str(made["customerBill"]["taxExcludedAmount"]["value"])) if code == 201 else f"{code} {made}"

    def check_money(self, name, supi, funded, want):
        """The balance paid `want`, holds nothing, and the bill has the same amount."""
        left, held = self.balance(supi)
        check(f"{name}: the balance paid", abs(funded - left - want) < Decimal("0.000002"),
              f"{funded - left:f} EUR, {want:f} by the records")
        check(f"{name}: nothing still held", held == 0, held)
        due = self.bill(supi)
        check(f"{name}: the bill", isinstance(due, Decimal) and abs(due - want) < Decimal("0.000002"), f"{due} EUR")
