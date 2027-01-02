## ADR-1082: Provisioning asks the product catalogue what a product is

**Date:** 2027-01-02. **Status:** Accepted (point 10 of the v0.6.0 scope, ADR-1024: provisioning asks the owners of data instead of reaching into their tables). First step of four.

**Context.** Since ADR-1023 each program has a login of its own, but `provisioning` still read six tables of the product catalogue: the one-time price and the term of a product, what it includes, its name, and its network profile.

**Decision.** `provisioning` asks the catalogue over TMF620, `GET /productOffering/{id}` and `GET /productOfferingPrice/{id}`, with its own certificate. Its login has no right in `product_catalog` any more; `80-owners.sql` also takes back what an earlier version had been given.

- **No answer is not "not sold".** An order `buy` is then answered with 503 and nothing is written; the same order can be sent again. An activation keeps what is done and goes on when it is sent again.
- **A renewal waits for the catalogue, also for more than a day.** A customer does not lose a package because a program was silent. Other failures end a renewal after a day as before (ADR-1072).
- **The network profile may come from the last known answer.** So a customer can be suspended while the catalogue is silent. A price never comes from an answer older than the next setting.
- **`product_catalog_keep_seconds` (5)**: an answer is used again for so long. Thousands of packages that end together ask for each product once. `product_catalog_base_url` is the address.
- The catalogue is asked before the database transaction starts, never in it.

**Rejected.**

- A copy of the catalogue in the database of provisioning: a second truth that has to be kept right.
- No memory of answers: a renewal of 1,000 packages would send at least 2,000 requests.
- The view or function in the catalogue's schema: still the same database, which point 10 wants to be able to separate.

**Limits.** A price changed in the catalogue counts for orders after up to 5 seconds. TMF620 carries prices as JSON numbers, so a price with more than about 15 digits is not exact. The foreign key from a subscription to its product stays in the database, so `charging` cannot be split yet; customers, balances and purses are still written directly (steps 2 and 3).

**Verified.** 2027-01-02, with PostgreSQL, the real product catalogue, NRF and UDR: `CustomerOrders.*` (with the new `ASilentCatalogueDelaysAnOrderAndLosesNoRenewal`), `ProductOfTheCatalogue.*`, `CompanyLimits.*` and `Purse.*`, 28 of 28; `SeedBundles`, 200 customers. On the real programs with the login `provisioning`, which has no right in the catalogue: `packages-in-containers.sh`, 55 packages, 168 customers, 435 charges, 0 wrong; `equal-traffic-in-containers.sh`, 1,080 customers, 52,750 charging records, 344 bills, 0 wrong. `check_rights.py` finds no missing right. Not tried: a catalogue that accepts connections and never answers (3 seconds are waited), and thousands of renewals at the same moment.
