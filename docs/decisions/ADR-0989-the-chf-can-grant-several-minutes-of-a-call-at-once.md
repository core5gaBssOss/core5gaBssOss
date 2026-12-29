## ADR-0989: The CHF can grant several minutes of a call at once

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** A price per minute was granted one minute at a time. A call of one hour then asks the CHF 60 times and leaves 61 CDRs. From v0.5.0 every test case has the same number of customers and of CDRs (ADR-0969), and with 2 million CDRs that many for one call do not fit.
In a network it is load without use: the price is known for the whole call.

**Decision:** a price for a time can have the characteristic `unitsPerGrant`, a number from 1 to 1000 in its `prodSpecCharValueUse`, beside `timeQuotaThreshold` and the others.

- The CHF grants that many units together and holds the money for all of them. What is charged stays the share that was used, so the price does not change.
- When the balance does not cover them, the CHF tries one unit before it refuses. A customer with money for one more minute can use it.
- It works the same for the SMF, for calls over Diameter Ro and for 2G and 3G calls over CAP, because all of them use the same grant.
- Without the characteristic nothing changes. A value outside the range is ignored with a warning.
- The calls of the product round are granted five minutes at a time: an hour writes 13 CDRs.

**Rejected alternatives.**

- *A price for five minutes.* The catalogue would no longer say what was sold.
- *A setting of the CHF, as for data (ADR-0970).* How far ahead to grant depends on the product: a cheap call at home and one from abroad differ.

**Not done.**

- Between five units and one there is no step: a balance for four minutes gives four grants of one.
- Volume and service units: data has its own limit, and events are charged by the number used.
- The product catalogue does not check the range when the price is made.

**Verified.** `ChfNoBalance.OnlyAnEmptyAccountIsReportedAsQuotaLimitReached` with a real CHF: 300 seconds and the money for them, 60 seconds when the balance has one minute left, nothing when it has none.
All 135 product cases in containers on 2026-12-30, 810 customers and 113 bills, 0 wrong; the calls over Diameter and CAP were granted five minutes at a time.
