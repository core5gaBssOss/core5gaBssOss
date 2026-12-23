## ADR-0857: The bundles and the 100,000 customers of the load run

**Date:** 2026-12-23. **Status:** Proposed.

**Context.** The v0.4.0 run on TESTMASTER needs 100,000 consumer and enterprise customers who hold the product shapes of
the README, not one tariff for all. The CHF can rate each customer from their own product (ADR-0850); nothing created
such customers in number.

**Decision.** `scripts/e2e-voice/bundles.json` lists nine bundles, their prices and their share of the customers, and a
standard tariff for what a bundle does not price. `seed_bundles.py` creates them through the product catalogue (TMF620)
and sends one customer order each to the provisioning service, which writes the customer, the balance and the network data.

| Bundle | Customers | README product shape |
|---|---|---|
| Data 10 GB; SMS 1000; 100 minutes | 20%, 5%, 10%, consumer, prepaid | data; service units; time-based |
| Combo of voice, SMS and data | 23%, consumer, prepaid | voice + data, with SMS |
| Family | 12%, consumer, prepaid | one balance for four customers |
| Data with speed steps | 10%, consumer, prepaid | throttling: 100, 10, 1 Mbps (ADR-0855) |
| Business Combo; Business slice; Business with roaming | 10%, 5%, 5%, enterprise, postpaid | combo; slice-scoped; roaming |

Which bundle a customer has depends only on their position, so every 100 customers have the whole mix and the run can be
checked against it. The `settings` step writes copies of the provisioning and CHF settings with the new offering ids; it
never changes `config/`. The prices are for the lab.

**Not done (disclosed).**

- The shared balances are written with SQL that the script prints: the balance service has no call that creates a bucket.
- UERANSIM has no visited network. `roaming_sessions.py` sends roaming sessions straight to the CHF, so only the price and the
  CDR of roaming are tested.
- A bundle is a price, not an allowance that runs out: "10 GB" is EUR 10 for each 10 GB, taken from the balance.
- The speed steps follow spending in a month. UPF throughput at each step is not measured by this change.

**Rejected alternatives.** Writing customers straight into the databases: faster, but the order flow would stay untested.
A random bundle per customer: the expected totals would then need the list of customers.

**Verified.** `SeedBundles` (1 test) with the real nrf, udr, product-catalog, subscriber-management and provisioning: 200
customers are onboarded by order, each bundle has its exact number of customers with the right charging mode, only the
speed-step bundle checked has the spending counter, and six families of four share a balance, also after applying the SQL
twice. `test_seed_bundles.py` (5 tests) checks the plan without services.

A local trial (by hand, not in CI) with 1,000 customers and 600 VoNR, VoLTE, 3G and 2G calls at 20 calls per second, against
the real CHF and balance service: no call failed, every charge is a whole number of seconds at the price of the customer's
own bundle, the seconds per service equal the generator's, and all balances, shared ones included, equal the CDRs. With SMS in
the mix (169 SMS and 431 calls, 769 charges) all SMS arrived and the same comparison was exact. That trial showed that the
CHF settled SMS too slowly; ADR-0858 fixes it. With
the fix, 60 calls and SMS per second for 33 s (2,000 in all, about 190 CDRs per second) were also exact. 600 data
sessions over Nchf from 600 customers, at home, on another slice and roaming, were charged at the right price too. Not
measured: 100,000 orders in one go, and data through the SMF and the UPF from these customers.

`check_charges.py` makes this comparison for a whole run from the CDRs and the balances (`test_check_charges.py`, 4 tests,
in CI). It takes the slice of the sessions as a setting, because a CDR does not name it.

`RUN.md` is the plan of the TESTMASTER run: customers, traffic, steps, pass limits and what the run does not show. `settings`
writes every changed settings file for it. A rehearsal of its commands with 1,000 customers, 900 calls and SMS at 30 a second
and 50 roaming sessions gave 1,204 charges, none wrong. The steps with UERANSIM phones and the speed measurement were not rehearsed.

**Settings a load run needs.** `CHF_CDR_BATCH_SIZE` above 1 (500 in the trial): with the default the CHF writes each CDR to
Doris before it answers, and in the trial every Ro call then passed the 5 s answer timeout. A batch not yet written is lost
if the CHF is killed (ADR-0672). PostgreSQL `max_connections` above 100, or smaller `db_pool_size` values: the default
pools of the BSS services and the CHF ran into that limit.
