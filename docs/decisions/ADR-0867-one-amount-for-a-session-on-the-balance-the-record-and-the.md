## ADR-0867: One amount for a session on the balance the record and the bill and it can be calculated again

**Date:** 2026-12-23. **Status:** Accepted. Closes gaps BSS-02 and BSS-01 of ADR-0860. Adds to ADR-0849, ADR-0850,
ADR-0853 and ADR-0445 (money has 6 decimals).

**Context.** The billing tests so far used a scripted balance system and catalogue. A run with the real ones showed:

- The balance was debited the unrounded amount (0.2469134) while the charging record and the bill had 6 decimals
  (0.246913). Over many sessions the ledger and the bills drift apart.
- A bill added its lines as binary fractions: 4.703701000000001 instead of 4.703701.
- A rating decision kept the name of the price but not the price, the grant or the settlement. After a price change
  nobody could show how an old charge came about.

**Decision.**

1. The amount of a session is rounded once, to 6 decimals, where it is calculated (`proportional_debit`), and never above
   what is held. The balance, the final charging record and the bill all take that number. The same for Nchf, Gy/Ro
   and CAP.
2. A bill adds its lines with the exact money type (`bss_sid::Micros`).
3. Each rating decision also keeps the unit price, the size of the unit and the units granted. When a session ends,
   one more decision (rule `session-settlement`) keeps what was reserved, granted and used, and the amount.
4. `GET /chf-admin/v1/charges/{chargingDataRef}` returns the decisions of a session and the charge calculated again from
   them, without the catalogue; `agrees` says whether it is the same. It needs a token with scope `chf-admin`. Not a
   3GPP resource, like the other `/chf-admin` ones. No operator screen shows it yet.

**Not done (disclosed).**

- Decisions are written on a best-effort basis (ADR-0060): when that write fails, the charge stands but cannot be
  calculated again. Decisions from before this change have no price, and the answer then has no `calculatedAgain`.
- One more database row for each session that reserved money. Its cost under load is not measured.
- The catalogue still has no PATCH; the test changes the price in the database.
- `customer_products` (ADR-0850) stays off by default.
- A session's usage above what was granted is still not charged (ADR-0297).

**Verified (2026-12-23).** `scripts/test/billing-in-containers.sh`: real CHF, catalogue, provisioning, subscriber management,
balance management, PostgreSQL and Doris, two prepaid customers on one DNN with their own products. Reserve 5, use 1:
the balance, the one ledger entry and the record say 1. With 1,234,567 octets: 1.234567 for one customer and 0.246913
for the other. A release sent twice and a release of an ended session change nothing. After the price is doubled a new
session costs 2.469134, and the old charge still calculates to 1.234567. Each customer's bill equals the sum of its
records. The script is not in CI; `RatingEvidence` (5 tests) and `BillRun.TheTotalHasNoRoundingErrorOfItsOwn` are.
The Gy/Ro and CAP endings write the same decision, but no test reads it there.

**Rejected alternatives.** Keeping every version of each price in the catalogue and rating again from it: it proves what
the catalogue says, not what the CHF used. Rounding in the balance system: the record and the bill would still differ.

**Update 2026-12-25 (ADR-0890).** The amount is the sum over the session's rating groups, rounded once after the sum. The
evidence has `ratingGroups`, and rating again reads them.
