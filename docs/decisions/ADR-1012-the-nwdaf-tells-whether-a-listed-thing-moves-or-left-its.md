## ADR-1012: The NWDAF tells whether a listed thing moves or left its area, never where it is

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** "Pay while it moves" and "Silent guard" (44 and 45 of [`PRODUCT_IDEAS.md`](../PRODUCT_IDEAS.md)) got their facts only from the test. The NWDAF collects the AMF's location reports already (`LOCATION_REPORT` of TS 29.518, ADR-0652).

**Decision:** The operator lists things in `location_facts`, by the beginning of their SUPIs, with the tracking areas they belong in. With `charging_facts` enabled the NWDAF tells the CHF about them:

- `moves`: true when a thing is in another cell than before, for `still_after_seconds` (300) from then on.
- `outside`: true when it is in none of its tracking areas, false when it is.

**A place is private.** The CHF never hears where something is, and nothing is told of anybody who is not listed. The list is for things. Whoever lists a person needs that person's consent; the NWDAF does not check it here.

**Limits.**

- A car that drives within one cell stands for the network, and one between two cells that alternate moves.
- The first cell after a start of the NWDAF is no movement.
- With several NWDAFs each sees only the reports that it gets.
- `outside` stays as it is while no report comes, also when the thing is switched off.
- Off as shipped.

**Rejected alternative.** The vehicle server (VAE) and its positions: it follows only vehicles that somebody asked about, and a rental car with an ordinary SIM does not register there.

**Verified.** `NwdafChargingFacts.ThePriceFollowsTheLoadOfTheSlice`, its last part, with real NRF, NWDAF and CHF: a car that moves, leaves its area and stands, and a phone that is not listed. The test brings the reports as the MFAF does.
