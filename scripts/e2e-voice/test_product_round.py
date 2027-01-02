#!/usr/bin/env python3
"""Tests of product_round.py: every product of the README has a test, and a wrong charge is found."""
import argparse
import contextlib
import glob
import io
import json
import os
import re
import tempfile
import unittest

import product_round as pr
import seed_bundles as sb


def readme_products():
    with open(sb.ROOT + "/docs/readme/products.md") as f:
        table = f.read().split("| Commercial product | Status |", 1)[1].split("\n\n", 1)[0]
    return re.findall(r"^\| \*\*(.+?)\*\*", table, re.M)


class Products(unittest.TestCase):
    def test_every_product_of_the_readme_has_a_test(self):
        self.assertEqual(sorted(readme_products()), sorted(pr.README_PRODUCTS))

    def test_the_readme_has_every_case_with_its_charge(self):
        with open(sb.ROOT + "/docs/readme/products.md") as f:
            readme = f.read()
        for number, (case, offering, _, eur) in enumerate(pr.CASES, 1):
            eur += pr.PASSES.get(offering, (0, 0.0))[1]
            self.assertIn("| %d | %s | %s | %s | %s |" % (number, offering, case, pr.amount(eur), pr.amount(eur / 2)), readme)

    def test_there_are_at_least_100_cases_for_100_customers_of_each_segment(self):
        self.assertGreaterEqual(len(pr.CASES), 100)
        self.assertEqual(len({c[:2] for c in pr.CASES}), len(pr.CASES))
        customers = pr.customers_of(999700900000001, 100)
        self.assertEqual({(c["case"], c["segment"]) for c in customers},
                         {(n, s) for n in range(len(pr.CASES)) for s in pr.SEGMENTS})
        self.assertEqual(len({c["supi"] for c in customers}), len(pr.CASES) * 200)

    def test_a_shared_balance_has_one_person_for_each_service(self):
        groups = {}
        for c in pr.customers_of(1, 100):
            if c["shared"]:
                groups.setdefault(c["bucket"], []).append((c["case"], c["segment"]))
        kinds = set(pr.SHARED_CASES.values())
        self.assertEqual(len(kinds), 1 + len(pr.PACKAGES) + len(pr.MORE_PACKAGES))
        self.assertEqual(len(groups), 200 * len(kinds))
        for members in groups.values():
            self.assertEqual([n for n, _ in members], [n for n, kind in pr.SHARED_CASES.items()
                                                       if kind == pr.SHARED_CASES[members[0][0]]])
            self.assertEqual(len({s for _, s in members}), 1)

    def test_a_session_reports_at_each_grant_and_uses_no_more(self):
        for megabytes, reports in ((500, [200]), (512, [204.8]), (1000, [512]), (5000, [512 * n for n in range(1, 10)])):
            _, _, body, last = pr.volume(megabytes)
            used = [body("imsi-1", n)["multipleUnitUsage"][0]["usedUnitContainer"][0]["totalVolume"] / pr.MB
                    for n in range(2, last + 1)]
            self.assertEqual(used, reports + [megabytes])
            self.assertNotIn("requestedUnit", body("imsi-1", last)["multipleUnitUsage"][0])
            for before, after in zip([0] + used, used):
                self.assertLessEqual(after - before, 512)

    def test_each_level_of_a_company_has_a_case_below_and_one_above_its_limit(self):
        grant = pr.GRANT / pr.GB
        for number, limits in pr.LIMIT_CASES.items():
            self.assertEqual(pr.CASES[number][1], pr.LIMITED)
            for visits in (1, 50):  # a grant and the 200 MB reported before, or not even a grant
                least = min(pr.limits_of(number, pr.CONSUMER, visits).values())
                fits = pr.CASES[number][3] > 0
                self.assertTrue(least >= 0.5 * (visits - 1) + 0.2 + grant if fits else least < grant, pr.CASES[number][0])
        self.assertEqual(len(pr.LIMIT_CASES), 22)

    def test_a_refused_request_costs_more_than_its_limit_and_less_than_the_others(self):
        found = 0
        for number, limits in pr.LIMIT_CASES.items():
            act = pr.CASES[number][2]
            if act[0] == "event" and act[-1] == "refused":
                body = act[2]("imsi-1", 1)
                asked = body["multipleUnitUsage"][0]
                price, = [x for x in pr.OFFERINGS[pr.LIMITED] if x["rating_group"] == asked["ratingGroup"]]
                eur = price["eur"] / price["per"][0] * asked["requestedUnit"]["serviceSpecificUnits"]
                self.assertEqual(body["oneTimeEventType"], "IEC")
                self.assertEqual([level for level, limit in limits.items() if limit < eur], [min(limits, key=limits.get)])
                found += 1
        self.assertEqual(found, 8)

    def test_a_package_costs_the_same_alone_and_from_a_shared_balance(self):
        for name in (*pr.PACKAGES, *pr.MORE_PACKAGES):
            cases = {case: eur for case, offering, _, eur in pr.CASES if offering == name}
            alone = {case: eur for case, eur in cases.items() if not case.startswith("shared: ")}
            self.assertEqual({"shared: " + case: eur for case, eur in alone.items()}, {c: e for c, e in cases.items() if c not in alone})

    def test_a_session_ends_once(self):
        self.assertEqual([pr.step(n, 3) for n in range(1, 6)], ["create", "update", "release", None, None])

    def test_every_named_test_exists(self):
        bundles = {b["key"] for b in sb.load_bundles(sb.HERE + "/bundles.json")["bundles"]}
        tested = {offering for _, offering, _, _ in pr.CASES}
        self.assertEqual(tested, set(pr.OFFERINGS))
        programs = set()
        for path in glob.glob(sb.ROOT + "/tests/integration/test_*.cpp"):
            with open(path) as f:
                programs |= {".".join(name) for name in re.findall(r"^TEST(?:_F)?\((\w+),\s*(\w+)\)", f.read(), re.M)}
        known = {"bundle": bundles, "round": tested, "command": {"bills", "shared-bills"},
                 "test": programs}
        for product, tests in pr.README_PRODUCTS.items():
            self.assertTrue(tests, product)
            for test in tests:
                kind, name = test.split(":", 1)
                self.assertIn(name, known[kind], product)


class Plan(unittest.TestCase):
    """docs/RELEASE_TEST_PLAN.md keeps up with the cases (ADR-0969)."""
    def setUp(self):
        with open(sb.ROOT + "/docs/RELEASE_TEST_PLAN.md") as f:
            self.plan = f.read()

    def test_each_product_of_the_round_is_in_the_plan_with_its_cases(self):
        for offering in pr.OFFERINGS:
            cases = sum(c[1] == offering for c in pr.CASES)
            self.assertIn("| %s | %d |" % (offering, cases), self.plan)

    def test_the_cases_are_those_of_a_release_and_no_release_has_fewer_than_the_one_before(self):
        cases = [int(n) for n in re.findall(r"^\| v[0-9.]+ \| (\d+)", self.plan, re.M)]
        self.assertIn(len(pr.CASES), cases)
        self.assertEqual(cases, sorted(cases))


    def test_the_total_since_the_first_release_is_the_sum_of_the_runs(self):
        part = self.plan.split("## Total since the first release")[1].split("## Cases by release")[0]
        rows = [[int(x.replace(",", "")) for x in re.findall(r"\*{0,2}([0-9][0-9,]*)\*{0,2} \|", line)[-2:]]
                for line in part.splitlines() if re.search(r"\d,\d{3}.*\|$", line)]
        self.assertGreater(len(rows), 4)
        self.assertEqual(rows[-1], [sum(r[i] for r in rows[:-1]) for i in (0, 1)])


class Check(unittest.TestCase):
    def setUp(self):
        self.customers = pr.customers_of(1, 1)
        self.cdrs = {c["supi"]: "%s\t%d\t%.9f\tRelease\n" % (c["supi"], c["rg"], c["eur"]) for c in self.customers}
        self.left = {}
        for c in self.customers:
            self.left.setdefault(c["bucket"], c.get("holds", pr.START) if c["prepaid"] else 0.0)
            self.left[c["bucket"]] -= c["eur"] + c["once"] if c["prepaid"] else 0

    def result(self, cdr=None, balance=None, held=0):
        first = self.customers[0]["supi"]
        cdrs = {**self.cdrs, **({} if cdr is None else {first: cdr})}
        rows = ["%s\t%.9f\t%g\n" % (b, v if balance is None or b != first else balance, held if b == first else 0)
                for b, v in self.left.items()]
        with tempfile.TemporaryDirectory() as folder:
            paths = {}
            for name, text in (("expected", json.dumps(self.customers)), ("cdrs", "".join(cdrs.values())),
                               ("balances", "".join(rows))):
                paths[name] = os.path.join(folder, name)
                with open(paths[name], "w") as f:
                    f.write(text)
            with contextlib.redirect_stdout(io.StringIO()):
                return pr.cmd_check(argparse.Namespace(**paths))

    def test_the_right_charges_pass(self):
        self.assertEqual(self.result(), 0)

    def test_each_wrong_thing_is_found(self):
        first, right = self.customers[0], self.cdrs[self.customers[0]["supi"]]
        line = first["supi"] + "\t%d\t%.9f\tRelease\n"
        self.assertEqual(self.result(cdr=line % (first["rg"], first["eur"] / 2)), 1, "the price of the other segment")
        self.assertEqual(self.result(cdr=line % (12, first["eur"])), 1, "another service")
        self.assertEqual(self.result(cdr=""), 1, "no CDR")
        self.assertEqual(self.result(cdr=right * 2), 1, "charged twice")
        self.assertEqual(self.result(held=0.5), 1, "money still held")
        self.assertEqual(self.result(balance=pr.START - 2 * first["eur"]), 1, "the balance paid twice")


class Cap(unittest.TestCase):
    """The octets of 2G and 3G calls, by hand from TS 29.078 (ADR-0985)."""

    def test_a_report_is_an_octet_string(self):
        self.assertIn(bytes.fromhex("0410a00ea003810101a1048002025882 0100"), pr.charging_report(60, active=False))
        self.assertIn(bytes.fromhex("040da00ba003810101a10480020258"), pr.charging_report(60, active=True))

    def test_the_answers_of_the_chf(self):
        self.assertEqual(pr.cap_answer(pr.tcap(bytes.fromhex(
            "651e" "480400000001" "490400000402" "6c10" "a10e" "020103" "020123" "3006" "8004" "a002" "8000")))[0], None)
        apply = bytes.fromhex("6525" "480400000001" "490400000402" "6c17" "a115" "020103" "020123"
                              "300b" "8009" "a007" "80020bb8" "8101ff")
        self.assertEqual(pr.cap_answer(pr.tcap(apply)), (300, b"\0\0\0\x01"))
        self.assertEqual(pr.cap_answer(pr.tcap(bytes.fromhex("6406490400000402"))), ("end", None))


if __name__ == "__main__":
    unittest.main()
