#!/usr/bin/env python3
"""Tests of product_round.py: every product of the README has a test, and a wrong charge is found."""
import argparse
import contextlib
import io
import json
import os
import re
import tempfile
import unittest

import product_round as pr
import seed_bundles as sb


def readme_products():
    with open(sb.ROOT + "/README.md") as f:
        table = f.read().split("| Commercial product | Status |", 1)[1].split("\n\n", 1)[0]
    return re.findall(r"^\| \*\*(.+?)\*\*", table, re.M)


class Products(unittest.TestCase):
    def test_every_product_of_the_readme_has_a_test(self):
        self.assertEqual(sorted(readme_products()), sorted(pr.README_PRODUCTS))

    def test_the_readme_has_every_case_with_its_charge(self):
        with open(sb.ROOT + "/README.md") as f:
            readme = f.read()
        for case, offering, _, eur, _ in pr.CASES:
            self.assertIn("| %s | %s | %.3f |" % (case, offering, sum(eur.values())), readme)

    def test_every_named_test_exists(self):
        bundles = {b["key"] for b in sb.load_bundles(sb.HERE + "/bundles.json")["bundles"]}
        tested = {offering for _, offering, _, _, _ in pr.CASES}
        self.assertEqual(tested, set(pr.OFFERINGS))
        known = {"bundle": bundles, "round": tested, "command": {"bills", "company-bill"}}
        for product, tests in pr.README_PRODUCTS.items():
            self.assertTrue(tests, product)
            for test in tests:
                kind, name = test.split(":", 1)
                self.assertIn(name, known[kind], product)


class Check(unittest.TestCase):
    def result(self, cdr="imsi-1\t1\t0.5\tRelease\n", balance="imsi-1\t999.5\t0\n"):
        with tempfile.TemporaryDirectory() as folder:
            paths = {}
            for name, text in (("expected", json.dumps([{"supi": "imsi-1", "case": "c", "bucket": "imsi-1", "eur": {"1": 0.5}}])),
                               ("cdrs", cdr), ("balances", balance)):
                paths[name] = os.path.join(folder, name)
                with open(paths[name], "w") as f:
                    f.write(text)
            with contextlib.redirect_stdout(io.StringIO()):
                return pr.cmd_check(argparse.Namespace(**paths))

    def test_the_right_charge_passes(self):
        self.assertEqual(self.result(), 0)

    def test_each_wrong_thing_is_found(self):
        self.assertEqual(self.result(cdr="imsi-1\t1\t0.6\tRelease\n"), 1, "another price")
        self.assertEqual(self.result(cdr=""), 1, "no CDR")
        self.assertEqual(self.result(cdr="imsi-1\t1\t0.5\tRelease\n" * 2), 1, "charged twice")
        self.assertEqual(self.result(cdr="imsi-1\t12\t0.5\tRelease\n"), 1, "another service")
        self.assertEqual(self.result(balance="imsi-1\t999.5\t0.5\n"), 1, "money still held")
        self.assertEqual(self.result(balance="imsi-1\t999.0\t0\n"), 1, "the balance paid more")
        self.assertEqual(self.result(balance=""), 1, "no balance")


if __name__ == "__main__":
    unittest.main()
