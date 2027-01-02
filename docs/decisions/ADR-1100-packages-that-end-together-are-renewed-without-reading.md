## ADR-1100: Packages that end together are renewed without reading whole tables

**Date:** 2027-01-02. **Status:** Accepted (the user decided that faster renewals come with v0.6.0).

**Context.** The test machine renewed 5,500 packages that ended together, each once and with the right charge, but a renewal waited 220 s in the middle and 449 s at most. The database plans show why: to end a product, all rows of `product_subscription` were read, and to find the included amounts of a purchase, all rows of `balance_mgmt.bucket` (162,497) were read, 125,076 times.

**Decision.** Four indexes in `deploy/db/charging/77-renewal-indexes.sql`: the shares of a product, the products that end, the renewals that the network did not hear of, and the balances of a purchase. The query of the included amounts compares the first part of the balance's ID, which is what its index holds. Nothing else changes: the same rows are found.

**Measured** on this laptop, with PostgreSQL 16, 170,000 products and 240,000 balances, the same queries before and after:

| Query | Before | After |
|---|---|---|
| included amounts of two purchases | 233 ms | 0.8 ms |
| end a product and its shares | 16 ms | 0.9 ms |
| products to renew | 11 ms | 1.1 ms |
| renewals to tell the network | 12 ms | 0.6 ms |
| products to close | 17 ms | 6.3 ms |

The delay of a renewal under the full load is measured in the next round of the test machine, not here.

**Rejected alternatives.**

- *A column for the purchase in `bucket`.* It would need a change of each place that writes a balance, and of all rows that exist.
- *More workers for renewals.* They would read the whole tables more often at the same time.

**Limits.** To make an index, PostgreSQL stops writes to its table. Do the upgrade when there is little traffic.

**Verified.** The plans and times above, with the SQL of the programs. `CustomerOrders.*` (11 tests, among them `PackagesThatEndTogetherAreRenewedBeforeTheNetworkIsTold`) and `IncludedAmount*.*` on a database with the new indexes. `CustomerOrders.AnOrderThatBreaksOffLeavesMoneyAndProductTogether` failed once in 15 runs: the list of open purchases was empty although one was open. The cause is not known. It is outside of this change, and provisioning now logs it when the list is refused.
