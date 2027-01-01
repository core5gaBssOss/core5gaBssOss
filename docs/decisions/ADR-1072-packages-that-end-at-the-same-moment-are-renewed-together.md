## ADR-1072: Packages that end at the same moment are renewed together

**Date:** 2027-01-01. **Status:** Accepted. Found in the package round of v0.5.0 on TESTMASTER. Corrects ADR-1006.

**Context.** On TESTMASTER 16,800 rows of 5,500 packages ended in one moment. All were renewed once and charged right, but one after the other: the median customer waited 433 s, the last about 20 minutes. Until then a customer has no package and pays the price of their own product. For each package the UDR was written first, and only then the package was bought again. The start of a month does the same to an operator.

**Decision:**

- **Renewals come first and need the database only.** Up to 1,000 in a step, several at a time: half of `db_pool_size` of `provisioning`, so that orders keep the other half. The steps follow each other without the pause of `product_end_check_seconds` while something gets done.
- **The network is told afterwards.** The renewed product carries `networkToTell` in its `characteristics`, written in the transaction of the renewal and taken away when the UDR has the customer. A restart forgets nobody. It is tried for a day, as the end of a product is.
- **Each step holds the lock of the customer,** also while the UDR is written, so that it cannot undo a suspension ordered at the same moment.
- **Only a customer who cannot pay, a customer who is not active, or a product that is not sold any more loses the renewal.** Any other error, such as a database that is busy, is tried again for a day. Before, every error ended the package.
- **Customers whom the UDR refuses do not hold up others:** those steps take customers in random order.

**Not done.**

- A session that began between the end and the renewal has the price of the customer's own product until the SMF hears of the change. The gap is shorter, not gone.
- The time for thousands of packages with the load of TESTMASTER is not measured yet.

**Rejected alternatives.** *A list of the customers to tell in memory*: lost at a restart. *Renewing before the end*: takes the money early, and a customer who leaves in time would have to get it back. *A longer wait in the test only*: customers would still be without a package.

**Verified:** `CustomerOrders.PackagesThatEndTogetherAreRenewedBeforeTheNetworkIsTold` (12 customers, the UDR away, a new start of the store, and money for one renewal only) and `CustomerOrders.ARenewalThatTheDatabaseMissedIsTriedAgain`; 34 tests of orders, included amounts and purses pass. 900 renewals at once took 2.1 s on the laptop, with two at a time. In containers with the real CHF, catalogue, provisioning, balances and Doris: 55 packages, 3 times each, 504 customers, 1,305 charges, 0 wrong, 0 stopped. Not yet run on TESTMASTER.
