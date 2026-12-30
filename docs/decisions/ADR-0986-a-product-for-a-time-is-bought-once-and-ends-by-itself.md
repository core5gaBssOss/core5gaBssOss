## ADR-0986: A product for a time is bought once and ends by itself

**Date:** 2026-12-30. **Status:** Accepted. For v0.5.0. Extends ADR-0850 and ADR-0876.

**Context.** There was no day pass with one fixed price. A customer had one product, each use had its price, and nothing ended by
itself. The catalogue has had what a pass needs since ADR-0752: a price of the type `oneTime`, and a term (`productOfferingTerm`, TMF620).

**Decision.**

1. `customerChange` has the action `buy`: a product with a term next to the customer's own. In one transaction the one-time price leaves the
   prepaid balance and the product starts, with its end and what was paid. The same order again does nothing twice. Without the money the
   order is refused (409). For a postpaid customer the price goes on the bill.
2. While it lasts, the pass is rated before the customer's own product. Its use has a price in the catalogue as always, 0 for a day pass.
   What it has no price for, such as calls with a data pass, is charged by the customer's own product.
3. The provisioning looks every `product_end_check_seconds` (5) for products whose time is over and writes the UDR. By that the SMF ends the open sessions,
   as after a change of the product (ADR-0876), and the next session has the customer's own price.
4. The CHF grants nothing from an ended product. A session that began on a pass gets `END_USER_SERVICE_DENIED` after its end, because a session
   is settled as a share of what it was granted and two prices would be averaged. The validity time of a grant ends with the pass.
5. The bill run asks subscriber management for what was bought in the period (`GET .../productCharge`, our own API) and adds one line for each. Without an answer there
   is no bill (503), because it would ask for too little.

**Not done (disclosed).**

- The price of a pass has no CDR: it is on the balance, in `adjust_balance` and on the bill. It does not count for spending limits (N28).
- Our SMF does not use the validity time. So data can flow until the check finds the end, at most what is granted.
- A session with calls and data on one charging reference stops for both when the pass ends.
- A shared balance does not pay for a pass, only the customer's own.
- No renewal, no cancellation with money back, no pass that starts later, no calendar day: the time runs from the order.
- A suspended customer cannot buy; the time of a pass runs on while they are suspended.

**Verified.** With the real UDR and database: `CustomerOrders.AProductIsBoughtForATimePaidOnceAndEndsByItself` sends one order six times at once, buys until the
balance is too small, and ends the passes, also after a time without the UDR. With the real CHF: `CustomerProducts.APassIsPaidOnceAndItsSessionDoesNotOutliveIt` (session, end of the pass, next
session, bill). The neighbouring tests of orders, customers and bills pass. With a simulated phone, `scripts/test/lifecycle-in-containers.sh`
(2026-12-30): a pass for one minute is bought during a session and paid once, its data costs nothing, its session ends 1.4 and 5.6 s after the minute (two runs) while data flows, and the next one has the customer's own price.

**Rejected alternatives.** *The CHF charges the price at the first use:* a session would have a fixed and a used price, on four interfaces, and two sessions at once
would have to agree who pays. *A CDR for the price:* the provisioning is no network function, and TS 32.291 has no name for it as a consumer. *The SMF asks again when the pass ends:* the
session would still have two prices.
