## ADR-0950: What is left of a grant is not counted as spent

**Date:** 2026-12-28. **Status:** Accepted. Found by the speed test of the v0.4.0 pilot, for v0.4.0. Changes ADR-0833.

**Context.** The SMF asks for the next grant when 80 % of the last one is used, and the UPF's new quota is "used so far plus the new grant". So
what was left of the last grant is given up. The CHF added the whole cost of each grant to the subscriber's spending counters and never took
that rest off before the session ended. With grants of 100 MB a phone was slowed down to 100 Mbit/s at 0.72 GB in place of 1 GB, to
10 Mbit/s at 1.52 GB in place of 2 GB, and to 1 Mbit/s at about 2.35 GB in place of 3 GB.

**Decision.**

1. With each grant the counters get its cost without the part of the last grant that was not used. So a counter holds what the session has used so
   far and the grant in use, and is ahead of the usage by one grant at most, however long the session is.
2. The rest is taken per rating group and UPF, from the usage in the request: a running total, or what came since the last report
   (`usage_settlement_mode`, IMS and Diameter). When a running total goes down, another counter has reported, and nothing is taken off.
3. The end of the session corrects the counters to what the session cost, as before. For that the session keeps what was counted for it.

**Not done (disclosed).**

- **The balance still holds the whole of each grant until the session ends**, 25 % more than was used with grants reported at 80 %. A prepaid
  customer can be refused data in a long session with a fifth of the balance unused; a new session can use it. Holding less is not safe yet: the
  settlement never takes more than was held, and two flows of one rating group on one UPF look like one to the CHF, so it could charge
  too little. The SMF has to tell them apart first.
- With two such flows the counter can be wrong by up to a grant for each report, until the session ends.
- A limit still comes up to one grant early, for each open session of the customer. Update 2027-01-01: a phone with an idle IMS session next to its data session was slowed down at 0.80, 1.84 and 2.80 GB in place of 1, 2 and 3 GB (v0.5.0 on the test machine, grants of 1 EUR at 10 EUR per GB). What was charged was right.
- CAP reports no usage before the end of a call, so there the counter works as before.

**Verified (2026-12-28).** `N28SpendingCounters.WhatIsLeftOfAGrantIsNotSpent` runs the real NRF, CHF and PCF through five requests of a session in both
reporting modes: each limit is crossed where usage plus one grant reaches it, and the end leaves the exact cost. The two other tests of that program and
the charging test programs pass. With a phone: the pilot repeats its speed test.

**Rejected alternatives.** Count only what was used: a limit would come up to a grant late, and calls, which report at the end, would not count while they
last. Ask at 100 % of a grant: the data stops until the answer is there (ADR-0891). Smaller grants: the error is 20 % of whatever the size is.
