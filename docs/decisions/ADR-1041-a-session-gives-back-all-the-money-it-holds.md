## ADR-1041: A session gives back all the money it holds

**Date:** 2026-12-31. **Status:** Accepted. Before the load run of v0.5.0.

**Context.** The 8 million record run of v0.4.0 ended with one customer whose EUR 295.912 stayed reserved. The charge of that session, EUR 236.25, was right, but the customer could not use the rest of the held money.

- The session lasted 34 hours and had 2,953 updates. The CHF adds their reservations as binary numbers, so its sum was a hair above the 295.912 which the balance held.
- The balance gives money back only if it holds at least that much, and refused the whole amount.
- Three reservations of 0.1 are enough: the sum is 0.30000000000000004. A customer with another open session does not see the fault, because the balance then holds more; the other session loses the hair instead.

**Decision:**

- **The balance knows the exact amount.** It keeps each reservation of a session as a decimal number. If the CHF gives back an amount within a millionth of all that the session holds, the balance gives back exactly all of it.
- An amount that differs more is a part, and is given back as asked.

**Rejected alternatives.**

- *Rounding the sum in the CHF.* Reservations may have more than 6 decimals, so a rounded sum could again be above what is held.
- *Taking whatever is left when the CHF asks for more than is held.* It would hide a real error in the charging.

**Limits.**

- Money that stayed held before this fix is not given back by it. This finds the sessions: `SELECT bucket_id, charging_data_ref, sum(amount_value) FROM balance_mgmt.reserve_balance WHERE status = 'completed' GROUP BY 1, 2 HAVING sum(amount_value) <> 0`. Sessions that are still open are in the list too.
- A reservation without a session reference (`x-chf-charging-data-ref`) is given back as asked.

**Verified:** `BalanceLossless.ASessionGivesBackAllItHoldsAlthoughItsSumIsAHairOff` and the other 41 balance tests (shared balances, company limits, included amounts, purses, worker pool). The statement from before the fix, run on PostgreSQL with 295.912 held and 295.91200000000003 asked, gives back nothing.
