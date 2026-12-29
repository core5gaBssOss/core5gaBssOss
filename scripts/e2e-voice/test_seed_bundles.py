#!/usr/bin/env python3
"""Tests of seed_bundles.py that need no running service."""
import argparse
import collections
import json
import os
import unittest

import seed_bundles as sb

HERE = os.path.dirname(os.path.abspath(__file__))


class Bundles(unittest.TestCase):
    def setUp(self):
        self.doc = sb.load_bundles(HERE + "/bundles.json")
        self.table = sb.bundle_table(self.doc)
        self.ids = {b["key"]: "id-" + b["key"] for b in self.doc["bundles"]}
        self.ids["standard-tariff"] = "id-standard"
        self.args = argparse.Namespace(first_imsi=999700000000001, first_msisdn=99970000000001, count=1000,
                                       balance=100.0)

    def test_half_are_enterprise_and_only_they_pay_afterwards(self):
        kinds = collections.Counter((b["segment"], b["charging_mode"]) for b in self.table)
        self.assertEqual(kinds, {("CONSUMER", "PREPAID"): 50, ("ENTERPRISE", "PREPAID"): 20,
                                 ("ENTERPRISE", "POSTPAID"): 30})

    def test_the_standard_tariff_prices_every_service_of_the_traffic_generator(self):
        priced = {p["rating_group"] for p in self.doc["standard_tariff"]["prices"]}
        with open(HERE + "/service-traffic.json") as f:
            used = {s["rating_group"] for s in json.load(f)["services"] if "rating_group" in s}
        self.assertLessEqual(used | {1, 2, 5}, priced)

    def test_an_order_carries_the_bundle_and_the_same_numbers_as_the_traffic(self):
        order = sb.order(99, self.args, self.table, self.ids, {"k": "", "opc": ""})
        self.assertEqual(order["supi"], "imsi-999700000000100")
        self.assertEqual(order["msisdn"], "99970000000100")
        self.assertEqual(order["productOfferingId"], "id-" + self.table[99]["key"])
        self.assertEqual(order["initialBalance"]["amount"], 0)

    def test_shared_balances_have_whole_families_and_departments(self):
        groups = sb.shared_groups(self.args, self.table)
        self.assertEqual(collections.Counter(len(g) for g in groups), {4: 20, 10: 20})
        for g in groups:
            self.assertEqual(g, list(range(g[0], g[0] + len(g))))
            self.assertEqual(len({self.table[i % 100]["key"] for i in g}), 1)

    def test_settings_give_the_speed_steps_to_their_bundle_only(self):
        with open(sb.ROOT + "/config/provisioning.json") as f:
            provisioning = json.load(f)
        with open(sb.ROOT + "/config/chf.json") as f:
            chf = json.load(f)
        before = set(provisioning["network_profiles"])
        provisioning, chf = sb.settings(self.doc, self.ids, provisioning, chf)
        self.assertEqual(set(provisioning["network_profiles"]) - before, {"id-speed-steps"})
        self.assertEqual(provisioning["network_profiles"]["id-speed-steps"]["policy_counter"], "speed-limit")
        self.assertEqual(chf["customer_products"]["default_offering_ids"], ["id-standard"])

    def test_the_traffic_follows_the_ports_of_the_machine(self):
        traffic = sb.read_json(HERE + "/service-traffic.json")
        sb.follow_ports(traffic, {"diameter_port": 13868, "cap_port": 12905},
                        {"nrf_base_url": "https://127.0.0.1:17777", "self_base_url": "https://127.0.0.1:17793"})
        self.assertEqual((traffic["chf"]["diameter_port"], traffic["chf"]["cap_port"]), (13868, 12905))
        self.assertEqual(traffic["sms"]["nrf_base_url"], "https://127.0.0.1:17777")
        self.assertEqual(traffic["sms"]["smsf_base_url"], "https://127.0.0.1:17793")


if __name__ == "__main__":
    unittest.main()
