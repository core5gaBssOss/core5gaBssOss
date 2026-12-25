#!/usr/bin/env python3
"""ADR-0857: the bundles of the load run and the customers who have them, through the real BSS APIs.

  seed_bundles.py catalog   --out ids.json          TMF620 prices and offerings from bundles.json
  seed_bundles.py settings  --ids ids.json --config-dir DIR --first-imsi N --first-msisdn N --count N
                                                    provisioning.json, chf.json, smsf.json and
                                                    service-traffic.json for this run, written to DIR
                                                    (never in place; --base-dir has the originals)
  seed_bundles.py customers --ids ids.json --first-imsi N --first-msisdn N --count N
                                                    one order per customer; resend to resume
  seed_bundles.py shared-balances ...               SQL for the balances that several customers share

Order: catalog, settings (restart provisioning, chf and smsf with them), customers, shared-balances.
RUN.md is the whole plan of a load run.

Customer i has IMSI first-imsi + i and number first-msisdn + i, as tools/service-traffic-gen expects.
Which bundle it has depends on i alone, so every range of 100 customers has the whole mix.

`customers` reads the SIM keys from SIM_K and SIM_OPC (32 hex digits); they are given to curl on its
standard input and are never written to a file or shown. CERT_DIR (default certs) has the client
certificates; the UDR and the BSS decide what they may do.
"""
import argparse
import json
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
CATALOG = os.environ.get("CATALOG_BASE", "https://127.0.0.1:7785") + "/tmf-api/productCatalogManagement/v4"
ORDERS = os.environ.get("PROVISIONING_BASE", "https://127.0.0.1:7802") + "/provisioning/v1/customerOrder"
BATCH = 1000


def curl_tls():
    certs = os.environ.get("CERT_DIR", "certs")
    return ["--cacert", certs + "/ca/ca.crt", "--cert", certs + "/hello-nf/cert.pem",
            "--key", certs + "/hello-nf/key.pem"]


def read_json(path):
    with open(path) as f:
        return json.load(f)


def load_bundles(path):
    doc = read_json(path)
    total = sum(b["share"] for b in doc["bundles"])
    if total != 100:
        raise SystemExit("bundles.json: the shares add up to %d, not 100" % total)
    for b in doc["bundles"]:
        if b["share"] % b.get("shared_by", 1) != 0:
            raise SystemExit("bundles.json: %s: the share must be a multiple of shared_by" % b["key"])
    return doc


def bundle_table(doc):
    """100 bundles: which one customer i has is table[i % 100]. Shared ones are in full groups."""
    table = []
    for b in doc["bundles"]:
        table += [b] * b["share"]
    return table


def price_body(owner, price):
    rgs = price["rating_group"]
    uses = [{"id": "rg", "name": "ratingGroup", "productSpecCharacteristicValue": [{"value": rgs}]}]
    if "scope" in price:
        uses.append({"id": "scope", "name": "chargingScope",
                     "productSpecCharacteristicValue": [{"value": price["scope"]}]})
    return {"name": "%s: %s" % (owner, price["name"]), "priceType": "usage", "lifecycleStatus": "Active",
            "unitOfMeasure": {"amount": price["per"][0], "units": price["per"][1]},
            "price": {"unit": "EUR", "value": price["eur"]}, "prodSpecCharValueUse": uses}


def post(url, body):
    out = subprocess.run(["curl", "-sS", "--fail-with-body", *curl_tls(), "-H", "content-type: application/json",
                          "-X", "POST", "--data-binary", "@-", url],
                         input=json.dumps(body), capture_output=True, text=True)
    if out.returncode != 0:
        raise SystemExit("POST %s failed: %s %s" % (url, out.stderr.strip(), out.stdout[:300]))
    return json.loads(out.stdout)


def cmd_catalog(args):
    doc = load_bundles(args.bundles)
    ids = {}
    for key, item in [("standard-tariff", doc["standard_tariff"])] + [(b["key"], b) for b in doc["bundles"]]:
        prices = [post(CATALOG + "/productOfferingPrice", price_body(item["name"], p))["id"] for p in item["prices"]]
        offering = post(CATALOG + "/productOffering",
                        {"name": item["name"], "lifecycleStatus": "Active", "isSellable": True,
                         "productOfferingPrice": [{"id": i} for i in prices]})
        ids[key] = offering["id"]
        print("%-18s offering %s, %d prices" % (key, offering["id"], len(prices)))
    with open(args.out, "w") as f:
        json.dump(ids, f, indent=2)


def settings(doc, ids, provisioning, chf):
    for b in doc["bundles"]:
        if "network_profile" in b:
            provisioning["network_profiles"][ids[b["key"]]] = provisioning["network_profiles"][b["network_profile"]]
    chf["customer_products"]["enabled"] = True
    chf["customer_products"]["default_offering_ids"] = [ids["standard-tariff"]]
    return provisioning, chf


def follow_ports(traffic, chf, smsf):
    """The generator calls the CHF, SMSF and NRF where the machine's own settings have them."""
    traffic["chf"].update(diameter_port=chf["diameter_port"], cap_port=chf["cap_port"])
    traffic["sms"].update(nrf_base_url=smsf["nrf_base_url"], smsf_base_url=smsf["self_base_url"])


def cmd_settings(args):
    if os.path.realpath(args.config_dir) in (os.path.realpath(ROOT + "/config"), os.path.realpath(args.base_dir)):
        raise SystemExit("--config-dir has the original settings; choose another folder")
    provisioning, chf = settings(load_bundles(args.bundles), read_json(args.ids),
                                 read_json(args.base_dir + "/provisioning.json"),
                                 read_json(args.base_dir + "/chf.json"))
    # One INSERT per CDR makes each charging answer wait for Doris (ADR-0672).
    chf["cdr_batch_size"] = args.cdr_batch_size
    chf["cdr_journal_dir"] = os.path.join(os.path.dirname(os.path.abspath(args.config_dir)), "cdr-journal")
    os.makedirs(chf["cdr_journal_dir"], mode=0o700, exist_ok=True)
    # The generator is the AMF of its SMS phones.
    traffic, smsf = read_json(HERE + "/service-traffic.json"), read_json(args.base_dir + "/smsf.json")
    smsf["amf_base_url"] = "https://%s:%d" % (traffic["sms"]["listen_address"], traffic["sms"]["listen_port"])
    follow_ports(traffic, chf, smsf)
    certs = os.path.abspath(os.environ.get("CERT_DIR", "certs"))
    traffic["sms"].update(cert=certs + "/af/cert.pem", key=certs + "/af/key.pem", ca=certs + "/ca/ca.crt")
    traffic["calls_per_second"] = args.per_second
    traffic["max_calls"] = args.max_calls
    for service in traffic["services"]:
        service.update(first_imsi="%015d" % args.first_imsi, subscribers=args.count)
    traffic["sms"].update(first_imsi="%015d" % args.first_imsi, first_msisdn=str(args.first_msisdn))
    os.makedirs(args.config_dir, exist_ok=True)
    for name, value in (("provisioning", provisioning), ("chf", chf), ("smsf", smsf), ("service-traffic", traffic)):
        path = "%s/%s.json" % (args.config_dir, name)
        with open(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "w") as f:
            json.dump(value, f, indent=2)
        print(path)


def order(i, args, table, ids, sim):
    b = table[i % 100]
    return {"idempotencyKey": "load-%015d" % (args.first_imsi + i), "supi": "imsi-%015d" % (args.first_imsi + i),
            "msisdn": str(args.first_msisdn + i), "segment": b["segment"], "chargingMode": b["charging_mode"],
            "productOfferingId": ids[b["key"]], "individual": {"givenName": "Load", "familyName": "Customer %d" % i},
            "initialBalance": {"usageType": "monetary", "unit": "EUR",
                               "amount": args.balance if b["charging_mode"] == "PREPAID" else 0},
            "sim": sim}


def quoted(text):
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


def cmd_customers(args):
    table, ids = bundle_table(load_bundles(args.bundles)), read_json(args.ids)
    sim = {"k": os.environ.get("SIM_K", ""), "opc": os.environ.get("SIM_OPC", "")}
    if not all(re.fullmatch("[0-9A-Fa-f]{32}", v) for v in sim.values()):
        raise SystemExit("SIM_K and SIM_OPC must each be 32 hex digits")
    done, failed = 0, []
    for start in range(args.start, args.count, BATCH):
        batch = range(start, min(start + BATCH, args.count))
        blocks = []
        for i in batch:
            tls = curl_tls()
            blocks.append("\n".join(["url = " + quoted(ORDERS), 'header = "content-type: application/json"',
                                     "data-binary = " + quoted(json.dumps(order(i, args, table, ids, sim))),
                                     'output = "/dev/null"', 'write-out = "%d %%{http_code}\\n"' % i]
                                    + ["%s = %s" % (tls[k][2:], quoted(tls[k + 1])) for k in range(0, len(tls), 2)]))
        out = subprocess.run(["curl", "-sS", "--parallel", "--parallel-max", str(args.parallel), "--max-time", "60",
                              "-K", "-"], input="\nnext\n".join(blocks), capture_output=True, text=True)
        answers = dict(line.split() for line in out.stdout.splitlines() if len(line.split()) == 2)
        failed += ["%d (HTTP %s)" % (i, answers.get(str(i), "none")) for i in batch if answers.get(str(i)) != "201"]
        done += sum(answers.get(str(i)) == "201" for i in batch)
        print("%d onboarded, %d failed" % (done, len(failed)), flush=True)
        if len(failed) > args.max_failures:
            break
    if failed:
        raise SystemExit("not onboarded: " + ", ".join(failed[:20]))


def shared_groups(args, table):
    """Lists of customers with one balance: `shared_by` neighbours in the same bundle."""
    groups, open_group = [], []
    for i in range(args.count):
        b = table[i % 100]
        if "shared_by" not in b:
            continue
        open_group.append(i)
        if len(open_group) == b["shared_by"]:
            groups.append(open_group)
            open_group = []
    return groups


def cmd_shared(args):
    table = bundle_table(load_bundles(args.bundles))
    print("BEGIN;")
    for group in shared_groups(args, table):
        supis = ["imsi-%015d" % (args.first_imsi + i) for i in group]
        bucket = "shared-" + supis[0]
        print("INSERT INTO balance_mgmt.bucket(id,usage_type,remaining_value_unit,remaining_value_amount,status,"
              "is_shared) VALUES('%s','monetary','EUR',%.2f,'active',true) ON CONFLICT (id) DO NOTHING;"
              % (bucket, args.balance * len(group)))
        for n, supi in enumerate(supis):
            print(PARTY_SQL % {"bucket": bucket, "supi": supi, "n": n})
    print("COMMIT;")


PARTY_SQL = ("INSERT INTO balance_mgmt.bucket_related_party(bucket_id,party_id,ordinal) SELECT '%(bucket)s','%(supi)s',%(n)d "
             "WHERE NOT EXISTS (SELECT 1 FROM balance_mgmt.bucket_related_party WHERE bucket_id='%(bucket)s' "
             "AND party_id='%(supi)s');")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bundles", default=HERE + "/bundles.json")
    sub = parser.add_subparsers(dest="command", required=True)
    c = sub.add_parser("catalog")
    c.add_argument("--out", required=True)
    c = sub.add_parser("settings")
    c.add_argument("--ids", required=True)
    c.add_argument("--config-dir", required=True)
    c.add_argument("--base-dir", default=ROOT + "/config")
    c.add_argument("--first-imsi", type=int, required=True)
    c.add_argument("--first-msisdn", type=int, required=True)
    c.add_argument("--count", type=int, required=True)
    c.add_argument("--cdr-batch-size", type=int, default=500)
    c.add_argument("--per-second", type=float, default=10, help="calls and SMS per second")
    c.add_argument("--max-calls", type=int, default=0, help="0: until stopped")
    for name in ("customers", "shared-balances"):
        c = sub.add_parser(name)
        c.add_argument("--first-imsi", type=int, required=True)
        c.add_argument("--count", type=int, required=True)
        c.add_argument("--balance", type=float, default=1000000, help="EUR per prepaid customer")
        if name == "customers":
            c.add_argument("--ids", required=True)
            c.add_argument("--first-msisdn", type=int, required=True)
            c.add_argument("--start", type=int, default=0, help="first customer, to resume")
            c.add_argument("--parallel", type=int, default=16)
            c.add_argument("--max-failures", type=int, default=100)
    args = parser.parse_args()
    {"catalog": cmd_catalog, "settings": cmd_settings, "customers": cmd_customers,
     "shared-balances": cmd_shared}[args.command](args)


if __name__ == "__main__":
    sys.exit(main())
