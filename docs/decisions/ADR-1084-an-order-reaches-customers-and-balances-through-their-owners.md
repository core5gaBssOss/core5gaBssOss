## ADR-1084: An order reaches customers and balances through their owners

**Date:** 2027-01-02. **Status:** Accepted (point 10 of the v0.6.0 scope, ADR-1024). Third step, after ADR-1082 and ADR-1083.

**Context.** `provisioning` wrote customers and balances in one database transaction. That kept money and product together, and it bound three programs to one database.

**Decision.** `provisioning` has no right in the database `charging` any more and keeps only its orders. It asks the customer management (`/internal-customer/v1`) and the balance management (`/internal-balance/v1`). Each does its part of an order in one transaction, and once, however often it is asked.

- **Activation:** the customer first, then the first balance. Until the UDR has the SIM, the last step, nobody can use either.
- **Purchase and renewal:** the balance management takes the price and makes the included amounts (`balance_mgmt.order_operation`, state `open`). Then the customer gets the product, with the times that the balance management chose. If the customer management refuses, the purchase is undone at once.
- **Broken off in between:** every `product_end_check_seconds`, `provisioning` looks for purchases that have been open for a minute. If the customer has the product, the purchase is `kept`; if not, it is `undone` and the money is back. The same order can be sent again after that.
- Both owners give up a request after 5 seconds of waiting for the database, and `provisioning` waits for 12. So a purchase cannot arrive after it was undone.
- Whether a product can be paid, and whether its members' limits fit, is checked before the order is written down.

**Rejected.**

- A transaction over two databases (two-phase commit): a program that stops in between leaves locks that a person has to remove.
- The product first and the money after it: a customer who cannot pay would have the product for a moment.
- Events over Kafka: the caller wants to know at once whether the order is done.

**Limits.** 1,000 renewals at the same moment take 7.4 s on a laptop; inside one database 900 took between 2 and 3 s (ADR-1072). The foreign keys between the schemas are still there, so the database cannot be split yet. For up to about a minute a customer may see a price taken for a product that they do not have, when a program stops at that moment. The internal paths accept any program with a certificate of the installation.

**Verified.** 2027-01-02, with the real NRF, UDR, product catalogue, customer and balance management on PostgreSQL: `CustomerOrders.*`, `CompanyLimits.*`, `Purse.*` and `ProductOfTheCatalogue.*`, 29 of 29. `AnOrderThatBreaksOffLeavesMoneyAndProductTogether` loses the answer of each owner in turn and compares money, product and included amounts. On the real programs: `packages-in-containers.sh` 55 packages and 435 charges, `ideas-in-containers.sh` 53 products and 164 charges, `equal-traffic-in-containers.sh` 52,750 charging records and 344 bills, 0 wrong in each; `SeedBundles`, 200 customers. `check_rights.py`: `provisioning` needs no right in `charging`. Not tried: a program killed during an order (the lost answers stand for it), and the upgrade of an installation with unfinished orders.
