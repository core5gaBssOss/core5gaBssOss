## ADR-1006: A product includes amounts that run out

**Date:** 2026-12-30. **Status:** Accepted (the user asked for at least 50 packages of several services in v0.5.0, for consumers and
for enterprises with shared models, without MMS).

**Context.** A product either had a price for each use or was free without an end for a time (ADR-0986). A package such as "20 GB, 500
minutes and 100 SMS for EUR 15 a month" could not be sold: nothing counted what was left.

**Decision:**

- A price can say what the product includes: the characteristic `included` `{"name", "amount", "unit", "then": "pay" or "stop"}`. It is
  not a TMF620 field. The price itself is for what goes beyond. Prices with the same name, such as those of VoNR and VoLTE, share one amount.
- Buying the product (`buy`, ADR-0986) makes a balance of each amount, in whole octets, seconds or units, in the transaction that takes the
  price.
- The CHF takes from that balance before it charges. It asks for "up to" a grant (header `x-chf-take-up-to`), and the balance answers in one
  locked step with what it took, so many who share an amount never get more than there is. The outbox gives back what no session came to
  count, as for money (ADR-0862, ADR-0958).
- At the end of a session the included units count first. Only the use beyond them is paid. What a condition makes free (ADR-1003) does not
  use up the amount.
- `buy` also takes `members`, who use the same amounts, `memberLimits` for each of them, and `renew`: the product is bought again when it
  ends, as long as the balance covers it. `GET /provisioning/v1/included/{supi}` says what is left.
- The operator console has both: the purchase with members, limits and renewal, and a table of what is left. Its backend lets a shop add only its
  own customers as members and see only their amounts.

**Rejected alternatives.**

- A counter in the CHF's Valkey: a second place for what a customer owns, without the audit, the limits and the repair of the balances.
- Money at a price of zero: it cannot run out.
- A new amount at the start of each calendar month: a package bought on the 30th would be worth two.

**Verified.** `IncludedAmountOfAPrice.*`, `IncludedAmountOfASession.*`, `IncludedAmountOfAnOrder.*` and `IncludedAmount.*` (among them 60
members who take from one amount at once). `scripts/test/packages-in-containers.sh`: the 55 packages of
[`PRODUCT_PACKAGES.md`](../PRODUCT_PACKAGES.md) on the real CHF, catalogue, provisioning, balances and Doris, 168 customers, 435 paid charges,
0 wrong; each amount inside, to its last unit and beyond, and again after its renewal. `BffSecurity.AnAgentCannotSeeOrCreateCustomersOutsideTheirShop` has the rule for members, and
`gui/web/scripts/render_smoke.py` opens the table in a browser.

`ChfIncludedAmounts.ACallOverRoAnotherOverCapAndLteDataUseOnePackage`: one package used by an IMS call (Ro), a 2G/3G call (CAP) and LTE data (Gy).

**Not done.**

- While one session holds a grant, another member can find the amount empty and pay, although the first then gives some back.
- What is left is not taken along to the next period, and members cannot be changed until the next purchase.
- Between the end of a package and its renewal are up to `product_end_check_seconds` (5). A session in them has the price of the
  customer's own product.
- A product that was bought twice ends for a running session with the later purchase.
- A price with `unitPooling` cannot include an amount.
- The CDR has the volume but not how much of it was included; the rating decision has it (`included`).
- It needs the CHF's setting `customer_products` (ADR-0850), which is off in the shipped configuration: without it the CHF does not know who
  bought what.
- The tests send the requests of an SMF, NEF, IMS node, MSC and LTE gateway; no phone or real MSC was used.
