## ADR-0849: The final charging record carries what the session cost and its currency

**Date:** 2026-12-23. **Status:** Proposed.

**Context.** A bill is made from the session's final CDR (`operation` Release, ADR-0311). Since
ADR-0297 the balance is debited in proportion to what was used, but the Release row kept the
session's whole reservation (`reserved_total`) and no currency, on Nchf and on Diameter Gy/Ro. A
postpaid bill therefore asked for the granted amount, not the used one: a session granted 1 MB
that used a quarter of it was billed for the full MB. ADR-0848 found this and fixed it for SMS only.

**Decision:** The Release row carries the amount finalised against the balance (`amount_to_debit`)
and its currency, for every service, on both paths. A session that cost nothing has no amount, so
it makes no line on the bill. The currency is kept with the reservation in Valkey
(`reserved_currency`), written with the amount. The column keeps its name, `reserved_cost`.
Create and Update rows are unchanged: they carry what each request reserved.

**Not done.**

- Records written before this change keep the reserved amount. Bills already made from them, and
  the running v0.3.3 qualification run's records, are not corrected; the used amount is in the
  balance ledger.
- The Release row has no rating group (except SMS), used volume, serving network or roaming flag,
  so a bill line does not show them and roaming usage is not marked.
- A session with several rating groups gets one amount, settled in proportion to its total usage.
- `feature_extract.sql` (`total_spend`) adds up all rows of a session, reservations included, so it
  still overstates spending. The MCP server reads only final records, so its figure is now right.
- CAP writes no final CDR of its own.

**Verified (2026-12-23).** `release_cdr_amount_tests`, real nrf and chf with Doris, PostgreSQL and
Valkey and a scripted catalogue and balance: a session that used 250,000 of 1,000,000 octets at
1 USD is billed 0.25 USD, and one that used nothing is not billed. The CHF before this change fails
both (it bills 1.00, and bills the empty session). `ChfRoCharging`, with the real balance
management: a call of 330 of 600 granted seconds is billed 1.10 EUR, what the balance lost.
`CdrBillingChain`, `ProportionalDebit`, `spending_counter_tests` pass. `sms_charging_integration_tests`
passed 7 of 7, after one start-up failure (the SMSF gave no answer in 20 s) that did not come back
in 58 more runs of that test and is not explained. Not tested: a running deployment, load.

**Rejected alternatives.** Correcting the amount in the bill run: it would need the usage and the
tariff again, and every other reader of the CDR would still see the wrong figure. A second column
for the settled amount: a schema migration of the largest table, and Release rows have no use for
the reserved figure, which the Create and Update rows already carry.

**Update 2026-12-25 (ADR-0890).** Each rating group of a session is now settled at its own price, and the amounts are added.
The final record still has one amount.
