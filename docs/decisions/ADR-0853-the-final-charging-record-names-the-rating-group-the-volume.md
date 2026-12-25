## ADR-0853: The final charging record names the rating group, the volume and the network

**Date:** 2026-12-23. **Status:** Proposed.

**Context.** ADR-0849 put the settled amount on the final CDR. The row still had no rating group, no volume
and no network, so the bill line made from it could not show them, although `billing_items.cpp` reads them.

CAP (2G/3G calls) was worse: it wrote no final row at all, so those calls were paid from the balance but
never reached a bill.

**Decision.** On the final row of a session, for N40 and Diameter (Gy, Ro):

- `rating_group`: when the final request reports exactly one. With several, the row is the sum of all and
  names none; the Update rows have them one by one.
- `used_total_volume`: what the session was settled on.
- `serving_plmn` and `is_roaming`: as on the other rows (ADR-0311), from the final request.

A CAP call now writes its final row, with the settled amount and the rating group, when its last
ApplyChargingReport comes. The rows of a call are numbered by the CHF; before, they took the TCAP invoke ID,
which can come again in one call and would overwrite a row.

The bill calls an IMS or CAP line "Voice call"; before, both said "Data usage".

Readers that add up all rows would now count a session twice, so they changed: `feature_extract.sql` takes
the volume from the other rows, and `train_quota_sizing.py` leaves the final row out.
`feature_extract.sql` also takes the spend from the final rows only; before, it added what was held to what
was settled.

**Not done (disclosed).** A CAP final row has no volume and no network; the seconds of a call have no column, so
the bill line shows its amount only. With `usage_settlement` on the release figure, the volume is the one in the final request.

**Verified.** `ReleaseCdrAmount` (3 tests) with the real nrf, chf and Doris: the bill line of a roaming session has its volume, rating group and network, and a CAP call reaches the bill. The Diameter final row and the changed SQL and Python readers have no test of their own.

**Update 2026-12-25 (ADR-0890).** The amount of a session with several rating groups is right now; the row still names one
group, and the bill has one line for the session.
