## ADR-1003: Prices that depend on what is true in the network

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** Most of the products of [`PRODUCT_IDEAS.md`](../PRODUCT_IDEAS.md) have a price that depends on something that happens in the network: the quality is missed, a drone arrives, a slice is empty, a car moves. The charging request does
not say so, and TS 32.291 has no field for it.

**Decision:**

- **Facts.** The CHF keeps facts by whom they are about: a subscriber, a person (`msisdn-...`), a group, a slice (`slice-<sst>-<sd>`) or `network`. `PUT /chf-admin/v1/facts/{subject}/{fact}` with `{"value", "until"?}` sets one. This is our own API,
  with a token for `chf-admin`. Facts are in Valkey with their history of eight days, so every CHF of a set sees the same.
- **Which price.** `chargingScope` (ADR-0303) can ask for `fact.<name>`, and for a number from `min` to `max`. The facts at the first charge hold for the whole session: the customer knows the price before the use begins.
- **How much of it.** `chargedWhile` charges only the part of the time in which a fact is true. `chargedIf` charges when it is true at the end. `otherwisePercent` is what the rest costs. `freeBelowSeconds` makes a short use free.
- **Whether at all.** `refuseIf` refuses, also the next grant of a session that runs.
- **`cheapest`.** Of all the products of the customer the cheapest that fits is taken, not the first.
- **It can be checked.** The part that was charged is stored with the rating evidence (ADR-0867), so the amount can be calculated again.
- These are characteristics of a TMF620 price, so a new product needs no new code. A characteristic that is not understood grants nothing and is logged.

**Limits.**

- **Few facts are told by network functions:** ADR-1004 has the first ones. The test tells the others.
- `chargedWhile` counts from the first grant to the end by the clock of the CHF. It is a part of the time, also for a price per GB: what was used in which minute is not known. A fact that comes late counts late.
- `cheapest` compares the price of a unit; prices per GB and per hour cannot be compared.
- A session holds its full price until it ends, also when it will cost nothing.
- Energy (36, 37) is an estimate of the NWDAF, nothing measures it here. The record of "Proof of place" is not signed yet.

**Verified.** `ChargingCondition.*`, 6 tests without I/O. `scripts/test/ideas-in-containers.sh`: 53 products, each for a consumer and an enterprise, 162 charges, 0 wrong, with every share, purse and balance. It showed on the way that a product which grants nothing is no refusal, so `refuseIf` was added.

**Rejected alternatives.**

- **A rule in the code for each product:** 53 products would be 53 changes of the CHF.
- **New fields in the charging request:** they would not be of TS 32.291.
- **The CHF asks the network functions at each charge:** every charge would wait for them.
