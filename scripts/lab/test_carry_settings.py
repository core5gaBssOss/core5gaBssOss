#!/usr/bin/env python3
"""python3 scripts/lab/test_carry_settings.py"""
import unittest

from carry_settings import NONE, carry, new_ports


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

    def test_a_new_setting_with_a_port_is_named(self):
        old = {"port": 1, "nrf": "https://127.0.0.1:7777", "gone": "x:80"}
        machine = {"port": 7, "nrf": "https://127.0.0.1:17777", "sub": {"a": 1}}
        new = {"port": 1, "nrf": "https://127.0.0.1:7777", "gone": "x:80", "udm": "https://127.0.0.1:7780", "pfcp_bind_port": 8806,
               "backup": {"udsf": "https://127.0.0.1:7830/x", "ttl_seconds": 86400}, "urls": ["http://a:8040"], "sub": {"a": 1, "li_port": 0},
               "supported": True, "transport": 5, "time": "10:30:00"}
        self.assertEqual(new_ports(old, machine, new), ["udm", "pfcp_bind_port", "backup.udsf", "urls[0]"])
        self.assertEqual(new_ports(NONE, NONE, {"port": 1, "ports": [2]}), ["port", "ports[0]"])


if __name__ == "__main__":
    unittest.main()
