#!/usr/bin/env python3
"""python3 scripts/lab/test_carry_settings.py"""
import unittest

from carry_settings import NONE, carry


class Carry(unittest.TestCase):
    def test_new_settings_come_and_the_machines_changes_stay(self):
        old = {"port": 1, "n3": {"address": "a", "mtu": 1}}
        machine = {"port": 7, "n3": {"address": "b", "mtu": 1}}
        new = {"port": 1, "n3": {"address": "a", "mtu": 2, "buffer": 5}, "journal": ""}
        self.assertEqual(carry(old, machine, new),
                         ({"port": 7, "n3": {"address": "b", "mtu": 2, "buffer": 5}, "journal": ""},
                          ["port", "n3.address"], []))

    def test_what_a_person_has_to_look_at(self):
        out, carried, notes = carry({"gone": 1, "both": 1, "out": 1}, {"gone": 2, "both": 2}, {"both": 3, "out": 1})
        self.assertEqual(out, {"both": 2, "out": 1})
        self.assertEqual(carried, ["both"])
        self.assertEqual([n.split(":")[0] for n in notes], ["gone", "both", "out"])

    def test_a_removed_setting_that_was_not_changed_needs_nobody(self):
        self.assertEqual(carry({"gone": 1}, {"gone": 1}, {}), ({}, [], []))

    def test_a_list_is_one_value_and_an_added_entry_stays(self):
        out, _, notes = carry({"peers": ["a"], "map": {}}, {"peers": ["b"], "map": {"x": 1}}, {"peers": ["a"], "map": {}})
        self.assertEqual((out, notes), ({"peers": ["b"], "map": {"x": 1}}, []))

    def test_a_file_the_old_version_did_not_have(self):
        self.assertEqual(carry(NONE, {"port": 9}, {"port": 1, "b": 2}), ({"port": 9, "b": 2}, ["port"], []))


if __name__ == "__main__":
    unittest.main()
