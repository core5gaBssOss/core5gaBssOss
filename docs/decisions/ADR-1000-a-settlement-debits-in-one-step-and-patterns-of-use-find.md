## ADR-1000: A settlement debits in one step, and patterns of use find what single charges do not

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** The product round charges each customer once, one after the other. The user asked for products that combine the new functions of v0.5.0 and for new patterns of test.
The first pattern, ten people who use one shared balance at the same moment, found a fault: a balance that pays for seven uses served nine. The CHF settled a use in two requests:
it gave the held money back (`reserveBalance`, negative), then debited it (`adjustBalance`). Between them another member could reserve the same money; the debit then failed with only a log
line, and that use was not paid. This broke the rule that nothing is used beyond what is granted.

**Decision:** The balance management gives back and debits in one transaction. `scripts/e2e-voice/usage_patterns.py` runs nine patterns of use on the real CHF.

- The CHF sends the cost with the unreserve in the header `x-chf-debit`, as it sends `x-chf-charging-data-ref`: internal, not of TMF654. The answer has `x-debit-status`. Both records are written as before, so
  reports and the evidence of a charge do not change. A settlement is one request in place of two.
- Without `x-debit-status` in the answer, from an older balance management, the CHF debits as before.
- A repeat with the same key gets the first answer, with the status of the debit.
- The patterns: a whole day on one bill; random use of three things at once, against a model that adds up by itself, with a printed seed; each request sent twice; a balance used to the last cent and topped up; a rush of ten
  on one balance; a rush of ten on the limit of a department; a changed product; a pause; a CHF killed while sessions are open, with the last report sent again.
- 106 new product cases, 250 in all, which divide 100,000 customers evenly: packages for drone operators, vehicle fleets, warehouses, partners, a whole company, drone delivery, remote driving and rescue teams, alone and from a shared
  balance; passes for a week, a month, a drone, an event and a journey; limits for the new services, with requests that must be refused. They are catalogue data.
- A bill has no line for what a pass covers. Free sessions had none already; free requests had a line of 0.

**Rejected alternatives.**

- *Debit from the held part with a second request.* Correct too, but a CHF that dies between the two leaves money held, and it costs a request more.
- *Lock the balance while a member settles.* It would hold a database connection over two requests.

**Limits.** During an upgrade with CHFs of both versions, an old CHF that finishes the settlement of a new one that died would debit a second time. Upgrade the CHFs of a set together. The patterns have 180 customers; they look for faults of order
and time, not of load. Drones, vehicles, tags and partners are requests of a script at the CHF.

**Verified.** 2026-12-30, in containers: `patterns-in-containers.sh`: 180 customers, 727 charges, 0 wrong; before the change the rush served nine in place of seven. `products-in-containers.sh`: 250 cases, 1,500 customers, 194 bills, 0 wrong.
`BalanceLossless.WhatWasUsedIsPaidThoughOthersWantTheSameMoney`, `BalanceLossless.ASettlementGivesBackTheRestAndIsDoneOnce`, `test_product_round.py`.
