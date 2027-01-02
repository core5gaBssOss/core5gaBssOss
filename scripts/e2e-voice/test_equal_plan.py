#!/usr/bin/env python3
"""Tests of equal_plan.py: all cases get the same, nothing is lost by rounding, and what cannot be done is named."""
import struct
import types
import unittest
from unittest import mock

import equal_plan as ep
import equal_traffic as et
import product_round as pr


class Plan(unittest.TestCase):
    def test_shares_add_up_and_differ_by_one_at_most(self):
        for total, parts in ((2000000, 214), (50000, 107), (7, 3), (8000, 8000)):
            shares = ep.shares(total, parts)
            self.assertEqual((sum(shares), len(shares)), (total, parts))
            self.assertLessEqual(max(shares) - min(shares), 1)

    def test_every_case_and_segment_gets_the_same(self):
        cells, wrong = ep.plan(10000000, 100000)
        self.assertEqual(wrong, [])
        self.assertEqual(len(cells), 2 * len(pr.CASES))
        self.assertEqual((sum(c["customers"] for c in cells), sum(c["rows"] for c in cells)), (100000, 10000000))
        for key in ("customers", "rows"):
            self.assertLessEqual(max(c[key] for c in cells) - min(c[key] for c in cells), 1)
        for segment in pr.SEGMENTS:
            self.assertEqual(sum(c["customers"] for c in cells if c["segment"] == segment), 50000)

    def test_the_visits_give_exactly_the_rows_and_every_customer_has_one(self):
        for c in ep.plan(10000000, 100000)[0]:
            self.assertEqual(c["visits"] * c["each"] + c["more"], c["rows"])
            self.assertLessEqual(c["more"], c["visits"])
            self.assertGreaterEqual(c["visits"], c["customers"])

    def test_the_rows_of_a_round_are_those_that_the_chf_wrote(self):
        # Retest of v0.4.0 on the test machine, 2026-12-29: 83,400 rows for 200 customers of each case.
        # Calls were granted a minute at a time then (ADR-0989).
        prices = [{**price, "at_once": 1} for price in pr.OFFERINGS["calls"]]
        with unittest.mock.patch.dict(pr.OFFERINGS, {"calls": prices}):
            rows = [ep.rows_of_visit(offering, act) for _, offering, act, _ in pr.CASES[:107]]
        self.assertEqual(200 * sum(rows), 83400)

    def test_the_first_part_of_a_release_test_fits(self):
        self.assertEqual(ep.plan(2110000, 100000)[1], [])

    def test_a_case_with_too_many_rows_for_each_customer_is_named(self):
        _, wrong = ep.plan(2000000, 100000)
        self.assertIn("Data 10 GB | all 10 GB", {case for case, _, _ in wrong})
        with self.assertRaises(ValueError):
            ep.cell(100, 50, 3)


class Traffic(unittest.TestCase):
    def setUp(self):
        self.cells, _ = ep.plan(10000000, 100000)
        self.customers = et.customers_of(self.cells, 999700800000001)

    def test_the_rounds_send_exactly_the_planned_cdrs(self):
        rows = {}
        for number in range(max(c["visits"] for c in self.customers)):
            case_of = {}
            for (supi, act, more), c in zip(et.uses_of(self.customers, number),
                                            [c for c in self.customers if number < c["visits"]]):
                self.assertEqual(supi, c["supi"])
                key = (c["case"], more)
                if key not in case_of:
                    case_of[key] = ep.rows_of_visit(pr.CASES[c["case"]][1], act) + more
                rows[c["case"], c["segment"]] = rows.get((c["case"], c["segment"]), 0) + case_of[key]
        self.assertEqual(rows, {(c["case"], c["segment"]): c["rows"] for c in self.cells})

    def test_nobody_runs_out_of_money(self):
        for c in self.customers:
            self.assertGreaterEqual(c["start"], c["visits"] * c["eur"] + (0 if c["limited"] else 100))

    def test_half_of_each_case_and_segment_is_prepaid_and_half_postpaid(self):
        kinds = {}
        for c in self.customers:
            if c["shared"] or c["limited"]:
                self.assertTrue(c["prepaid"])
            else:
                kinds.setdefault((c["case"], c["segment"]), []).append(c["prepaid"])
        self.assertEqual({segment for _, segment in kinds}, set(pr.SEGMENTS))
        for kind in kinds.values():
            self.assertLessEqual(abs(2 * sum(kind) - len(kind)), 1)

    def test_a_bill_for_a_postpaid_customer_of_each_case_and_segment(self):
        want, who = et.billed(self.customers, 1)
        self.assertEqual(set(want), set(who))
        billed = [c for c in self.customers if "acc-" + c["supi"] in want]
        self.assertFalse(any(c["prepaid"] for c in billed))
        open_cases = {(c["case"], c["segment"]) for c in self.customers if not c["prepaid"] and c["eur"]}
        self.assertEqual({(c["case"], c["segment"]) for c in billed}, open_cases)
        self.assertEqual(len(billed), len(open_cases))
        c = billed[0]
        self.assertEqual(want["acc-" + c["supi"]], (c["visits"] * c["eur"] + c["once"], c["visits"] + (c["once"] > 0)))
        self.assertNotIn("acc-" + c["supi"], et.billed(self.customers, 1, [c["supi"]])[0])

    def test_a_session_that_reports_once_more_uses_the_same(self):
        for case, _, act, _ in pr.CASES:
            if act[0] == "session":
                for more in (0, 1, 2):
                    used = [list(act[2]("imsi-1", n, more)["multipleUnitUsage"][0]["usedUnitContainer"][0].values())[1]
                            for n in range(2, act[3] + more + 1)]
                    if act[1] == pr.STREAM:  # an MB-SMF reports each part by itself
                        whole = [act[2]("imsi-1", n)["multipleUnitUsage"][0]["usedUnitContainer"][0]["downlinkVolume"]
                                 for n in range(2, act[3] + 1)]
                        self.assertEqual(sum(used), sum(whole), case)
                        self.assertTrue(all(0 < part <= pr.GRANT for part in used), case)
                        continue
                    self.assertEqual(used, sorted(used), case)
                    self.assertEqual(used[-1], list(act[2]("imsi-1", act[3])["multipleUnitUsage"][0]["usedUnitContainer"][0]
                                                    .values())[1])

    def test_the_check_finds_a_missing_cdr_a_wrong_charge_and_a_wrong_balance(self):
        cdrs, left = {}, {}
        for c in self.customers:
            offering, act = pr.CASES[c["case"]][1:3]
            cdrs[c["supi"]] = (c["visits"] * ep.rows_of_visit(offering, act) + c["more"], c["visits"], c["visits"] * c["eur"])
            if c["prepaid"]:
                left[c["bucket"]] = left.get(c["bucket"], 0) + c["start"] - c["visits"] * c["eur"] - c["once"]
        balances = {b: (v, 0.0) for b, v in left.items()}

        def bad(cdrs, balances):
            cells, wrong = et.check(self.customers, cdrs, balances)
            return sum(plan != rows for _, _, _, plan, rows, _ in cells), sum(c[5] for c in cells), wrong
        self.assertEqual(bad(cdrs, balances), (0, 0, 0))
        first = self.customers[0]["supi"]
        rows, finals, cost = cdrs[first]
        self.assertEqual(bad({**cdrs, first: (rows - 1, finals, cost)}, balances), (1, 0, 0))
        self.assertEqual(bad({**cdrs, first: (rows, finals, cost + 0.01)}, balances), (0, 1, 0))
        self.assertEqual(bad(cdrs, {**balances, first: (balances[first][0], 0.5)}), (0, 0, 1))

        # A postpaid customer's balance is there with nothing on it, or not there at all.
        later = next(c["supi"] for c in self.customers if not c["prepaid"])
        self.assertEqual(bad(cdrs, {**balances, later: (0.0, 0.0)}), (0, 0, 0))
        self.assertEqual(bad(cdrs, {**balances, later: (-0.01, 0.0)}), (0, 0, 1))
        self.assertEqual(bad(cdrs, {**balances, later: (0.0, 0.5)}), (0, 0, 1))

        # A customer set aside: fewer CDRs are right, but only when the balance lost what they say.
        def aside(cost, left):
            cells, wrong = et.check(self.customers, {**cdrs, first: (1, 1, cost)}, {**balances, first: (left, 0.0)}, [first])
            return sum(plan != rows for _, _, _, plan, rows, _ in cells), sum(c[5] for c in cells), wrong
        full = balances[first][0] + cost
        self.assertEqual(aside(0.0, full), (0, 0, 0))
        self.assertEqual(aside(0.0, full - 0.01), (0, 0, 1))
        self.assertEqual(aside(cost + 0.01, full - cost - 0.01), (0, 1, 0))

    def test_a_request_without_an_answer_is_counted_and_a_wrong_answer_ends_the_run(self):
        answers = {"a": "201", "b": "000", "c": "503"}

        def curl(*_, **__):
            out = "".join("\n%d %s /x\n" % (n, code) for n, code in enumerate(answers.values()))
            return types.SimpleNamespace(stdout=out, stderr="")
        with mock.patch.object(pr.subprocess, "run", curl):
            ask, failed = {k: ("https://127.0.0.1:9/", {}) for k in answers}, []
            tls = ["--cacert", "a", "--cert", "b", "--key", "c"]
            self.assertEqual(pr.post_many(ask, "201", tls, failed=failed), {"a": "/x"})
            self.assertEqual(failed, ["b", "c"])
            with self.assertRaises(SystemExit):
                pr.post_many(ask, "201", tls)
            answers["c"] = "403"
            with self.assertRaises(SystemExit):
                pr.post_many(ask, "201", tls, failed=[])

    def test_a_session_without_units_is_counted_and_the_others_go_on(self):
        octets = ("32251@3gpp.org", 421, "!Q", 100, 100, b"")

        class Socket:
            def __enter__(self):
                return self

            def __exit__(self, *_):
                return False

        def exchange(_, command, __, body):
            if command != 272:
                return {}
            granted = b"" if b"imsi-2;" in body else pr.avp(431, pr.avp(421, struct.pack("!Q", 100)))
            return {456: granted}
        people = [("imsi-%d" % n, 1, octets, "0", 0) for n in (1, 2, 3)]
        with mock.patch.object(pr.socket, "create_connection", lambda *_, **__: Socket()), mock.patch.object(pr, "exchange", exchange):
            failed = []
            self.assertEqual(pr.in_parallel(pr.diameter, people, 1, failed), 2 + 1 + 2)
            self.assertEqual(failed, ["imsi-2"])
            with self.assertRaises(SystemExit):
                pr.in_parallel(pr.diameter, people, 1)

    def test_a_call_without_time_is_counted_and_the_others_go_on(self):
        answers = iter([(60, b"1"), ("end", None), (None, b"2"), (60, b"3"), ("end", None)])
        with mock.patch.object(pr.socket, "socket"), mock.patch.object(pr, "cap_answer", lambda _: next(answers)):
            failed = []
            self.assertEqual(pr.cap([("imsi-%d" % n, 1, 60, "0", 0) for n in (1, 2, 3)], failed), 5)
            self.assertEqual(failed, ["imsi-2"])


if __name__ == "__main__":
    unittest.main()
