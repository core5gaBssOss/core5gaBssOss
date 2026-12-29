#!/usr/bin/env python3
"""Tests of check_charges.py: right charges pass, and each kind of wrong one is found."""
import unittest

import check_charges as cc
import seed_bundles as sb

FIRST = 999700000000001
SLICE = {"sst": 1, "sd": "000001"}


class Charges(unittest.TestCase):
    def setUp(self):
        self.doc = sb.load_bundles(sb.HERE + "/bundles.json")
        self.check = cc.Check(self.doc, FIRST, 100, 1000.0, SLICE)
        self.at = {}
        for i, b in enumerate(self.check.table):
            self.at.setdefault(b["key"], i)

    def cdr(self, key, rating_group, cost, volume=0, roaming=0):
        self.check.cdr("imsi-%d\t%s\t%s\t%d\t%d\n" % (FIRST + self.at[key], rating_group, cost, volume, roaming))

    def balance_lines(self, change=None):
        rows = {}
        for i, b in enumerate(self.check.table):
            rows["imsi-%d" % (FIRST + i)] = (1000.0 - self.check.spent[i]) if b["charging_mode"] == "PREPAID" else 0.0
        for group in sb.shared_groups(self.check, self.check.table):
            for i in group:
                rows["imsi-%d" % (FIRST + i)] = 1000.0
            rows["shared-imsi-%d" % (FIRST + group[0])] = 1000.0 * len(group) - sum(self.check.spent[i] for i in group)
        rows.update(change or {})
        return ["%s\t%.6f\t0.00\n" % row for row in rows.items()]

    def test_the_right_price_of_each_service_passes(self):
        self.cdr("combo", 12, 90 * 0.02 / 60)
        self.cdr("data-10gb", 12, 90 * 0.05 / 60)  # not in the bundle: the standard tariff
        self.cdr("sms-1000", 5, 0.01)
        self.cdr("data-10gb", 1, 0.005, volume=5000000)
        self.cdr("business-roaming", 1, 0.1, volume=5000000, roaming=1)
        self.cdr("business-roaming", 1, 0.0045, volume=5000000)
        self.cdr("family", 1, 0.00375, volume=5000000)
        self.check.balances(self.balance_lines())
        self.assertEqual(self.check.wrong, [])
        self.assertEqual(self.check.units[12], 180)

    def test_the_price_of_another_bundle_is_found(self):
        self.cdr("business-roaming", 1, 0.0045, volume=5000000, roaming=1)  # the home price
        self.cdr("combo", 5, 0.05)  # the standard price is not a whole number of the bundle's 0.02
        self.assertEqual(len(self.check.wrong), 2)

    def test_a_balance_that_differs_from_the_cdrs_is_found(self):
        self.cdr("combo", 5, 0.02)
        supi = "imsi-%d" % (FIRST + self.at["combo"])
        self.check.balances(self.balance_lines({supi: 999.96}))  # paid twice
        self.assertEqual(len(self.check.wrong), 1)
        self.assertIn(supi, self.check.wrong[0])

    def test_a_shared_balance_pays_for_all_its_members(self):
        self.cdr("family", 1, 0.00375, volume=5000000)
        shared = "shared-imsi-%d" % (FIRST + self.at["family"])
        self.check.balances(self.balance_lines({shared: 4000.0 + 0.01}))
        self.assertEqual(len(self.check.wrong), 1)


if __name__ == "__main__":
    unittest.main()
