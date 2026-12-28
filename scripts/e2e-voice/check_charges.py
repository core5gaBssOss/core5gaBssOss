#!/usr/bin/env python3
"""ADR-0857: is every charge of a load run the price of that customer's own bundle?

  check_charges.py --first-imsi N --count N --cdrs cdrs.tsv --balances balances.tsv [--balance EUR]

cdrs.tsv, from Doris (mysql -N), one line per service of a finished session, or per one-time event:
  SELECT subscriber_identifier, rating_group, IFNULL(reserved_cost, 0), IFNULL(used_total_volume, 0), is_roaming
  FROM cdr WHERE operation IN ('Release', 'Event')
balances.tsv, from PostgreSQL (psql -tAF$'\\t'):
  SELECT id, remaining_value_amount, reserved_value_amount FROM balance_mgmt.bucket

Take both when no session is open: money held for an open session shows as a difference.

Data is checked against the volume in the CDR. A CDR has no seconds or SMS count, so there the charge must be a
whole number of seconds or SMS at the customer's price; compare the printed totals with the traffic generator's report.
--slice-sst and --slice-sd name the slice of the run's sessions (the CDR does not have it).
Exits with 1 when something differs. Balances of customers without a CDR are checked as well.
"""
import argparse
import collections
import math
import os
import sys

import seed_bundles as sb

UNITS = {"MB": 1e6, "GB": 1e9, "MIN": 60.0, "unit": 1.0}
TOLERANCE = 1e-5  # EUR per charge; the CHF and Doris use binary floating point


def price_of(bundle, standard, rating_group, sst_sd, roaming):
    """EUR per octet, second or SMS, and whether it is a volume price."""
    here = {"sNSSAI": sst_sd, "roaming": roaming}
    for item in (bundle, standard):
        for p in item["prices"]:
            scope = p.get("scope", {})
            # The generator's calls are Ro or CAP by rating group, so "protocol" needs no check.
            if p["rating_group"] == rating_group and all(here[k] == v for k, v in scope.items() if k in here):
                amount, unit = p["per"]
                return p["eur"] / amount / UNITS[unit], unit in ("MB", "GB")
    return None


class Check:
    def __init__(self, doc, first_imsi, count, balance, sst_sd):
        self.table, self.standard = sb.bundle_table(doc), doc["standard_tariff"]
        self.first, self.count, self.balance, self.sst_sd = first_imsi, count, balance, sst_sd
        self.spent = collections.Counter()
        self.charges = collections.Counter()
        self.units = collections.Counter()
        self.eur = collections.Counter()
        self.wrong = []

    def customer(self, supi):
        i = int(supi.removeprefix("imsi-")) - self.first
        return i if 0 <= i < self.count else None

    def cdr(self, line):
        supi, rating_group, cost, volume, roaming = line.rstrip("\n").split("\t")
        i = self.customer(supi)
        if i is None:
            return
        cost, volume, bundle = float(cost), int(volume), self.table[i % 100]
        self.spent[i] += cost
        if rating_group == "NULL":  # nothing was used, or a record from before ADR-0949
            if cost > 0:
                self.wrong.append("%s: EUR %.6f without a rating group" % (supi, cost))
            return
        rating_group = int(rating_group)
        found = price_of(bundle, self.standard, rating_group, self.sst_sd, roaming == "1")
        if found is None:
            self.wrong.append("%s: rating group %d has no price" % (supi, rating_group))
            return
        price, by_volume = found
        units = volume if by_volume else round(cost / price)
        if abs(units * price - cost) > TOLERANCE:
            self.wrong.append("%s (%s): rating group %d charged EUR %.6f, expected %.6f"
                              % (supi, bundle["key"], rating_group, cost, units * price))
        self.charges[bundle["key"]] += 1
        self.eur[bundle["key"]] += cost
        self.units[rating_group] += units

    def balances(self, lines):
        have = {}
        for line in lines:
            bucket, remaining, reserved = line.rstrip("\n").split("\t")
            have[bucket] = (float(remaining), float(reserved or 0))
        shared = {}
        for group in sb.shared_groups(self, self.table):
            for i in group:
                shared[i] = group
        for i in range(self.count):
            supi, bundle = "imsi-%015d" % (self.first + i), self.table[i % 100]
            if i in shared:
                if shared[i][0] != i:
                    continue
                bucket, members = "shared-" + supi, shared[i]
            else:
                bucket, members = supi, [i]
            start = self.balance * len(members) if bundle["charging_mode"] == "PREPAID" else 0.0
            spent = math.fsum(self.spent[m] for m in members) if bundle["charging_mode"] == "PREPAID" else 0.0
            if bucket not in have:
                self.wrong.append("%s: no balance" % bucket)
                continue
            remaining, reserved = have[bucket]
            if abs(remaining - (start - spent)) > 0.001 or abs(reserved) > 0.001:
                self.wrong.append("%s: EUR %.4f left and %.4f held, the CDRs say %.4f and 0"
                                  % (bucket, remaining, reserved, start - spent))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bundles", default=sb.HERE + "/bundles.json")
    parser.add_argument("--first-imsi", type=int, required=True)
    parser.add_argument("--count", type=int, required=True)
    parser.add_argument("--cdrs", required=True)
    parser.add_argument("--balances", required=True)
    parser.add_argument("--balance", type=float, default=1000000, help="EUR per prepaid customer at the start")
    parser.add_argument("--slice-sst", type=int, default=1)
    parser.add_argument("--slice-sd", default="000001")
    args = parser.parse_args()
    check = Check(sb.load_bundles(args.bundles), args.first_imsi, args.count, args.balance,
                  {"sst": args.slice_sst, "sd": args.slice_sd})
    with open(args.cdrs) as f:
        for line in f:
            check.cdr(line)
    with open(args.balances) as f:
        check.balances(f)
    for key, n in sorted(check.charges.items()):
        print("%-18s %9d charges  EUR %.4f" % (key, n, check.eur[key]))
    for rating_group, n in sorted(check.units.items()):
        print("rating group %-5d %d octets, seconds or SMS" % (rating_group, n))
    for line in check.wrong[:20]:
        print("WRONG " + line)
    print("%d charges, %d customers, %d wrong" % (sum(check.charges.values()), args.count, len(check.wrong)))
    return 1 if check.wrong or not check.charges else 0


if __name__ == "__main__":
    sys.exit(main())
