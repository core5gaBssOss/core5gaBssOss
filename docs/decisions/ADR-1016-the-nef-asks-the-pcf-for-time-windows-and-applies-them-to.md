## ADR-1016: The NEF asks the PCF for time windows and applies them to one customer

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** The NEF kept the requests of `3gpp-bdt` and `3gpp-applying-bdt-policy` and did nothing with them. With the windows of ADR-1015 they can do what TS 29.522 V19.8.0 4.4.4 and 4.4.16 say, and "It can wait" (33 of [`PRODUCT_IDEAS.md`](../PRODUCT_IDEAS.md)) works.

**Decision:** With `background_data_at_pcf` of the NEF:

- A negotiation goes to the PCF (Npcf_BDTPolicyControl). The application gets the reference ID and the windows with their rating groups and bit rates, and chooses with a PATCH or a PUT. A PUT that changes anything else asks anew and gives the window before back.
- Applying a policy asks the UDM for the SUPI or the internal group and writes `BdtPolicyData` to the UDR (TS 29.519). The application never sees a SUPI.
- The PCF reads both in the UDR every `background_data.look_every_seconds` (30), and tells the CHF `window` also of the SUPI or the group, as it does for a slice.

**Limits.**

- A window opens for a customer up to `look_every_seconds` late, if it is applied while it is open already.
- The fact of a group is told under its internal ID. The CHF looks for facts of a group only by the external ID in a charge of the NEF, so a price for data does not see it yet.
- The NEF does not check that the reference ID belongs to the application that applies it.
- Areas, BDT warning notifications and their switch are kept and not passed on.
- Which negotiation is which at the PCF is in the memory of the NEF; after a restart the application asks anew. Its booking stays.
- Off as shipped; then the NEF only keeps the requests, as before.

**Verified.** `BdtPolicyControlIntegration.AnApplicationAppliesAWindowToOneCustomer` with real NRF, UDR, UDM, PCF, NEF and CHF.
