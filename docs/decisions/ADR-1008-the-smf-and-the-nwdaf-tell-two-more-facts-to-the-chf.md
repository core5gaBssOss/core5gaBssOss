## ADR-1008: The SMF and the NWDAF tell two more facts to the CHF

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** For 21 of the 53 products of [`PRODUCT_IDEAS.md`](../PRODUCT_IDEAS.md) only the test said what is true in the network (ADR-1004).
For two of them a network function already knows it.

**Decision:**

| From | Fact | About | Until | Product |
|---|---|---|---|---|
| SMF | `told-to-wait`, its congestion control refused a session with a back-off time (ADR-0939, TS 23.501 5.19.7) | the SUPI | the back-off time is over | 9 "No-wait promise" |
| NWDAF | `wh-per-gb`, the energy for a GB of the slice, from the QOS_MON reports of the SMF (ADR-0381) | the slice | the next value | 36 "Green data" |

- `ChargingFacts::tell` takes an end. Then the CHF forgets the fact by itself, and the sender needs no timer. If the CHF cannot be reached until
  then, the fact is dropped: it is over.
- Both are off until the setting `charging_facts` of the network function enables them. It is new in `config/smf.json`.

**Limits.**

- `told-to-wait` says that a new session was refused, for any DNN or slice. The customer's other sessions become free for that time too.
- `wh-per-gb` is an estimate from a power model with two numbers of the configuration, not a measurement.
- For 19 products still only the test tells the fact.

**Rejected alternative.** The SMF sends `false` when the wait is over: a timer for each phone, and a restart in between would leave the customer
with free use for ever.

**Verified.** `SmfChargingFacts.APhoneThatWasToldToWaitIsKnownUntilItMayComeAgain` and `NwdafChargingFacts.ThePriceFollowsTheLoadOfTheSlice`:
real NRF, SMF, NWDAF and CHF. The second also has the price that follows the energy.
