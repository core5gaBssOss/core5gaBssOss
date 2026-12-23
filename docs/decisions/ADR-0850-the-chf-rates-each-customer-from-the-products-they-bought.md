## ADR-0850: The CHF rates each customer from the products they bought

**Date:** 2026-12-23. **Status:** Proposed.

**Context.** Onboarding stores the product a customer orders and whether they are prepaid or postpaid
(ADR-0382), but the CHF read neither. It rated everybody from the first catalogue price that matched the
rating group and the scope, so two customers with different products for the same traffic paid the
same, and a postpaid customer needed a prepaid balance. The CHF source said so; the README product
table did not. Found while planning the v0.4.0 qualification run; user-directed (2026-12-23) to be
fixed before v0.4.0.

**Decision:**

1. `GET /bss-api/subscriberManagement/v1/subscriber/by-supi/{supi}` (our own API) also returns
   `productSubscriptions`: the `productOfferingId` of each product active now, oldest first, and on the
   other Subscriber reads too.
2. With `customer_products.enabled` in `config/chf.json`, the CHF rates only from those offerings, in
   that order, then from `default_offering_ids` (a standard tariff). Rating group and scope apply as
   before. `isSellable` does not: it is about new sales, and a customer keeps what they bought.
3. A customer without a matching product and default gets no units. Neither does one whose products
   cannot be read and are not remembered. After an outage starts, customers seen before keep the
   products last known.
4. A POSTPAID customer is charged without a balance: nothing is reserved or debited, and the
   final CDR puts the cost on the bill (ADR-0849). Their spending still counts for N28. The mode a session
   starts in holds until it ends.
5. Answers are remembered for `cache_seconds` (60), so a new product or mode can take that long.
6. Nchf, Diameter Gy/Ro and CAP go through the same function, so it holds for all three.

**Off by default.** A deployment that has no subscriber records would otherwise stop granting. Off,
the CHF rates as before.

**Not done (disclosed).**

- Suspended and terminated subscribers are not refused here. (They are since ADR-0876.)
- Products of an organisation's parent account do not reach its lines; each line needs its own.
- No credit limit for postpaid customers, other than an N28 spending limit.
- The memory is per CHF process, at most 500,000 customers; when full it starts again.
- One lookup per customer and `cache_seconds` is added to charging. Its cost under load is not measured.

**Rejected alternatives.**

- Reading the subscriber tables from the CHF: the CHF would depend on another component's schema.
- A scope on the SUPI in each price: the catalogue would list every customer.
- Falling back to the whole catalogue when nothing matches: a customer would be charged for a product
  that somebody else bought.

**Verified.** `CustomerProducts` (7 tests) with the real nrf and chf and a scripted BSS: own price per customer, withdrawn product, default product, nothing granted without either, postpaid without a balance, payment mode fixed at session start, and an outage of the lookup. Not run at 100,000 subscribers.
