## ADR-0968: Each release is tested with half enterprise customers, slice prices and company departments

**Date:** 2026-12-29. **Status:** Accepted.

**Context.** The user set a rule for every release: all products tested first, with 100,000 customers (50,000 consumer, 50,000 enterprise) and 2 million CDRs; then, if time permits
before the next release, 8 million more. The user also asked for products priced by slice and S-NSSAI, for enterprise shared bundles, and for a hierarchy in a company that shares voice, SMS and data.

**Decision:** The rule stands in `docs/RELEASING.md`, `CLAUDE.md` and RUN.md. `bundles.json` has 50 consumer and 50 enterprise customers in each 100, 20 of them in departments of ten that share a balance. The product round gets slice prices and a company with two departments.

- Slices: a price for each S-NSSAI, one price for two slices, one price for a slice together with a data network, and the general price for every other slice (ADR-0303).
- Shared balances (ADR-0307) pay for every service that is charged: data on 5G, 4G and Wi-Fi, calls, SMS, MMS, edge services, nearby discovery, API calls. The round has a family and a company with two departments, one person for each service. The CHF makes a bill for each department and one for the company (ADR-0314).
- Only catalogue data, balances and scripts: the code of v0.4.0 stays as it is tested.

**Company hierarchy, for v0.5.0.** Organisations and accounts can already have a parent in the data (TMF632, `parent_account_id`), but charging looks at one shared balance only. To build:
a reservation that holds at each level, employee, department and company, in one step, and is refused when one of them is empty; shared amounts of GB, minutes and SMS beside money; limits for an employee; the
screens for it. A reservation at three levels must never leave money held at one of them, so it gets its own decision and tests.

**Rejected alternatives.**

- *The hierarchy in v0.4.0.* It changes how the CHF reserves money, and the run under way would then not have tested the released code.
- *The new customer mix in the run under way.* Its customers exist and its charges are checked by position.
- *A shared balance for the whole company beside those of its departments.* The balance service gives an employee the first shared balance by name; with two, which one pays would be chance.

**Limits.** The department shares money, not a count of GB or minutes. The main traffic has one slice; the prices of the others are in the product round only, sent to the CHF without a phone. The new mix of customers has not run on the test machine yet. The v0.4.0 run has 80,000 consumer and 20,000 enterprise customers.

**Verified.** `products-in-containers.sh`: 44 of 44 cases, 44 of 44 customer bills, and the bills of the family, two departments and the company, all right. `test_seed_bundles.py` checks the 50/50 mix and that each shared balance has one whole group; `test_product_round.py` that the README has every case with its charge.
