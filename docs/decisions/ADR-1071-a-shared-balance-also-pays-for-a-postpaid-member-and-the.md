## ADR-1071: A shared balance also pays for a postpaid member, and the bill leaves that out

**Date:** 2027-01-01. **Status:** Accepted. Found when the user asked that all kinds of customers take part in the tests on TESTMASTER. Corrects ADR-0850 and ADR-1002.

**Context.** Consumers were always prepaid in our rounds, and the 53 products and 55 packages had prepaid people only. With postpaid people in every second play, 11 of the 53 products were wrong: a postpaid member of a purse did not draw from it. The CHF decided by the customer alone. So nothing was held, the purse was never used up, its end stopped nobody, and the cost went on the bill of the member.

**Decision:**

- At the first charge of a session of a postpaid customer, the CHF asks the balance management which balance the customer belongs to, as it does for a prepaid one. A shared one, such as a purse or the balance of a company, pays: the money is held and taken there, with its limits. Without one the bill pays, as before. The session keeps what was found.
- If the balance management does not answer, nothing is granted: it is not known who pays (as in ADR-0862).
- The bill of a postpaid customer leaves out sessions for which a balance held money. The bill of a shared balance has only what that balance paid for its postpaid members. `POST /internal-balance/v1/payers` of `balance-management` tells it, from the reservations, which already have the session (`reserve_balance.charging_data_ref`). No new column. Records of prepaid customers stay as they were on a bill.
- If that is not known, the bill is refused with 503: it could ask for something that was paid.
- **The rounds mix both kinds:** every second customer of a case, and every second play of a product or package, is postpaid, of both segments. Cases with a shared balance or a limit stay prepaid in `product_round.py`; the 53 products cover postpaid people there. `idea_products.py bills` compares the bill of each postpaid person.

**Not done.**

- One more request to the balance management for each new session of a postpaid customer. Its cost under load is not measured.
- A postpaid customer still has no credit limit of their own; that is part of v0.7.0 (ADR-1070).
- It needs `customer_products.enabled`, as the payment mode itself does.
- A bill without named customers (the whole cycle) is not filtered.
- Reservations older than what the database keeps cannot be asked. A bill has to be made before.

**Rejected alternatives.** *A column "who paid" in the charging records*: the better place in the long run, but it changes the table in Doris, its loading and the event bus just before a release. *Refusing postpaid members in a purse*: a school class or a building site has both.

**Verified:** `CustomerProducts.APurseAlsoPaysForAPostpaidMember`, which fails without the change, and `BalanceLossless.ChargingDataRefIsStoredAndSumsPerSession`. On the real CHF, catalogue, provisioning, balances and Doris, in containers: 53 products in 212 plays with 170 of 340 people postpaid, 0 wrong, and their 170 bills, 0 wrong; 250 cases with 2,000 customers and 225 bills, 0 wrong; 110 packages with 168 of 336 people postpaid, 0 wrong; 11 patterns, 0 wrong. The equal main traffic with 1,080 customers and 52,750 records, 0 wrong. Before the change 42 of the 53 products were right. Not yet run on TESTMASTER.
