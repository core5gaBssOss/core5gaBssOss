## ADR-1014: The VAE tells whether a person steers a vehicle from afar

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** "Hands on the wheel" (46 of [`PRODUCT_IDEAS.md`](../PRODUCT_IDEAS.md)): remote help is paid only for the minutes in which a person steers. Only the test told it. TS 23.286 9.19 has a session with one vehicle for remote driving, served since ADR-0997 (`VAE_SessionOrientedService`, TS 29.486).

**Decision:** With `charging_facts` enabled the VAE tells the CHF `person-steers` of the vehicle: true when it has agreed to such a session, false when its last one has ended.

**Limits.**

- The network knows that the session stands, not whose hands move. The application has to end it when the person lets go.
- A session with a vehicle that vanished stands until the application ends it.
- Any session of this service counts, whatever its service ID says.
- Off as shipped.

**Verified.** `VaeVehicles.ASessionStartsChangesAndEnds`: one session, a second beside it, both ended, and one that the vehicle refuses.
