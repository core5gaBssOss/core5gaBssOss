#!/usr/bin/env python3
"""Tests of equal_plan.py: all cases get the same, nothing is lost by rounding, and what cannot be done is named."""
import unittest

import equal_plan as ep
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
        rows = [ep.rows_of_visit(offering, act) for _, offering, act, _ in pr.CASES[:107]]
        self.assertEqual(200 * sum(rows), 83400)

    def test_a_case_with_too_many_rows_for_each_customer_is_named(self):
        _, wrong = ep.plan(2000000, 100000)
        self.assertIn("calls | VoNR, 1 hour", {case for case, _, _ in wrong})
        with self.assertRaises(ValueError):
            ep.cell(100, 50, 3)


if __name__ == "__main__":
    unittest.main()
