## ADR-0967: Every product of the README is charged and checked in every load run

**Date:** 2026-12-29. **Status:** Accepted.

**Context.** The user asked for every voice, SMS and data product of the README to be tested in all present and future runs, and for new products with each release.
The main traffic of the v0.4.0 run has nine bundles. It had no 24-hour pass, no price of one data network or UPF, no allowance shared by data and minutes, no 4G data over
Diameter Gy and no MMS. RUN.md said CI tests the day pass; no test of it existed. The enterprise bills had no script.

**Decision:** `scripts/e2e-voice/product_round.py` orders, charges and checks the products that the main traffic does not have, in each run; a test in CI fails when a product of the README has no test.

- One prepaid customer for each case at first; [ADR-0968](ADR-0968-each-release-is-tested-with-half-enterprise-customers-slice.md) makes it 107 cases for 100 consumers and 100 enterprise customers each. `check` compares the CDR, the balance and the money held with a charge worked out by hand; `bills` compares 100 enterprise bills with their CDRs.
- New products for functions that could already charge but had none: 4G data, Wi-Fi data, MMS, edge services, nearby discovery, API calls. Catalogue data only: no program and no setting changes.
- `README_PRODUCTS` names the tests of each row of the README's product table. A new row without a test fails, and so does a test that is gone.
- `scripts/test/products-in-containers.sh` runs the round on the real CHF, catalogue, provisioning, balances and Doris.
- The README lists the new products of each release. The user also set the v0.4.0 run to 2 million CDRs in place of 30 million.

**Rejected alternatives.**

- *New bundles in the main traffic of the running test.* Its customers and their charges are checked by position; a change in the middle spoils the check. The next run can have them from the start.
- *The MMSC, EES, 5G DDNMF and NEF themselves in the round.* They need settings, databases and phones that the test machine does not have. Their own tests cover what they send; the round covers the price.

**Limits.** The round has one session for each case, no load. 4G data comes from a scripted P-GW. Edge, nearby and API charges go to an account of a business partner in real use; here a customer
stands in. A pass by time is charged in proportion to the time used; one fixed price for a day is not built. A run of 2 million CDRs shows about 8.5 hours, not days.

**Verified.** In `products-in-containers.sh`, with the numbers in ADR-0968. `test_product_round.py`: a wrong price, a missing or second CDR, another service, money still held and a wrong balance are each found.
