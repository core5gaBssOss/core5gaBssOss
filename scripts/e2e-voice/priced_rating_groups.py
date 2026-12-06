#!/usr/bin/env python3
"""Read a TMF620 ProductOfferingPrice list (JSON array) on stdin; print one line per Active price
whose `ratingGroup` characteristic is one of the rating groups given as arguments.

Used by seed-voice-data-offering.sh: the CHF takes the first Active price that configures a rating
group (nfs/chf/src/charging_engine.hpp, ADR-0072), so an existing one would shadow a new one."""
import json
import sys


def priced(prices, wanted):
    out = []
    for price in prices:
        if price.get("lifecycleStatus") not in (None, "Active"):
            continue
        for use in price.get("prodSpecCharValueUse") or []:
            if use.get("name") != "ratingGroup":
                continue
            for value in use.get("productSpecCharacteristicValue") or []:
                rg = str(value.get("value"))
                if rg in wanted:
                    unit = price.get("unitOfMeasure") or {}
                    out.append("  RG%s  %s  %s  per %s %s" % (rg, price.get("id"), price.get("name"),
                                                             unit.get("amount"), unit.get("units")))
    return out


if __name__ == "__main__":
    for line in priced(json.load(sys.stdin), set(sys.argv[1:])):
        print(line)
