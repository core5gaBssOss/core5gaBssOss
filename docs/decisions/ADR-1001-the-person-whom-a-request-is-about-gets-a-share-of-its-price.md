## ADR-1001: The person whom a request is about gets a share of its price

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** The user asked for at least 50 products that are not common ([`PRODUCT_IDEAS.md`](../PRODUCT_IDEAS.md)). In the first group a part of a price goes to somebody else. When a partner's application asks the NEF
where a person is, the partner pays and the person gets nothing.

**Decision:** - **A price can have a share.** The characteristic `personSharePercent` (0 to 100) of a TMF620 product offering price is catalogue data. The partner pays the same price as without it.
- **Or a named balance.** The characteristic `share` with `percent` and `to` gives it to the balance that the price names: the owner of a building, of an edge server or of an application. Both work for one-time events and for sessions, of what the
  session costs in the end.
- **Whose share.** The person whom the request is about: `nEFChargingInformation.externalIndividualIdentifier` of TS 32.291, with the form `msisdn-<number>`. The provisioning writes this name to the logical resources (TMF654) of the
  customer's balance; a number belongs to one balance.
- **Once.** The share is part of the settlement that debits the partner, is kept in the same outbox, and has its own idempotency key. When the balance management does not answer, both are repeated, and neither counts twice.

**Limits.** A person is found by the MSISDN only. Somebody without a balance here gets nothing, and a line in the log says so. A customer from before this version has the name in the balance only after the next order. Whether the person agreed
is checked by the NEF and the CAPIF core function, not by the CHF. All CHFs of a set have to be of this version, because an older one drops the share from the outbox. Partners and people are simulated.

**Verified.** `NefCharging.ThePersonARequestIsAboutGetsAShareOfItsPrice` (nobody, a person, a balance management that is away, a stranger), and the patterns `partner` and `asked` of `scripts/test/patterns-in-containers.sh` with the real
balance management and Doris: 11 patterns, 220 customers, 807 charges, 0 wrong.

**Rejected alternatives.** - **A second charging request for the person:** it could be lost alone, and the partner's record would not show it.
- **The share taken from the billing at the end of the month:** a prepaid person would wait for it, and the bill of the partner would have to be read again.
