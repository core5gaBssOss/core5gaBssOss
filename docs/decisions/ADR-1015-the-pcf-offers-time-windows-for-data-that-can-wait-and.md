## ADR-1015: The PCF offers time windows for data that can wait, and books them

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** Npcf_BDTPolicyControl (TS 29.554) answered since ADR-0206, but offered no transfer policy, because nothing decided on one. "Patient machines" and "It can wait" (38 and 33 of [`PRODUCT_IDEAS.md`](../PRODUCT_IDEAS.md)) need a window.

**Decision:** The operator sets `background_data.windows` of the PCF: hours of each day, a rating group, the room for all transfers together, and the bit rates that are told. TS 29.554 V19.2.0 4.2.2.2 and 4.2.3.2 say the rest:

- The PCF offers the windows within the desired time that still have room for `numOfUes` times `volPerUe`, the soonest first, `most_offers` at most.
- One offer counts as chosen at once. Of several, the application chooses with a PATCH. Transfer policy 0 gives the window back.
- What is chosen is kept in the UDR as `BdtData` (TS 29.519). All PCFs read it there, also after a restart. A PCF removes it a day after its end.
- With `charging_facts` enabled the PCF tells the CHF `window` of the slice of the request: true from the opening of a booked window to its end, false when it is given back.

**Limits.**

- The room is a number of the operator. The load, the NWDAF, the area, the group and the energy indicator are not looked at.
- There is no BDT warning notification (4.2.4). The wish for one is kept.
- The Individual BDT policy itself is in the memory of the PCF. After a restart it cannot be changed; its booking stays.
- Deleting it does not give the window back; the text says only that the resource goes. Transfer policy 0 does.
- Two PCFs that book in the same moment can go over the room.
- The fact is about the whole slice. A request without an S-NSSAI is booked, and no fact is told.
- The PCF does not put the window's rating group and bit rates into the PCC rules of a session.
- When no window has room the answer is 403 without a cause, as TS 29.554 has none for it. Without windows in the configuration the answer is as before.
- As shipped there are no windows, and `charging_facts` is off.

**Verified.** `BdtPolicyControlIntegration.OffersBooksAndTellsWhenAWindowIsOpen` with real NRF, UDR, PCF and CHF: two offers, a choice, a full window, one offer that counts at once, no room, a window that is given back.
