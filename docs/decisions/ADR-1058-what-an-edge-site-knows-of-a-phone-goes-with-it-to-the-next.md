## ADR-1058: What an edge site knows of a phone goes with it to the next site

**Date:** 2026-12-31. **Status:** Accepted. First part of step 4 of ADR-1032.

**Context.** A phone's edge client that registered at another EES started there from nothing (ADR-1052), although it had brought the ID of its context.

**Decision.** The EES serves and uses `Eees_EECContextRelocation` (TS 29.558 5.10, `TS29558_Eees_EECContextRelocation.yaml`), in `nfs/ees/src/contexts.cpp`.

| Case (TS 23.558) | What happens |
|---|---|
| The phone registers with `eecCntxId` and `srcEesId` (8.9.2.2) | this EES gets the context from the other one. What the phone says itself is newer. Without an answer it starts anew |
| Another EES asks for a context | it gets it, and the registration here ends in a minute, so that a lost answer can be asked for again. When it asks for some servers only, those are forgotten, and the registration ends with the last one |
| Another EES brings a context (8.9.2.3) | the client is registered here. The answer has the registration and, when asked for, the ways of moving that all support |

- **The other EESs** are the setting `peer_ees`: EES ID, address and the NF instance ID in their tokens. An EES that is not there gets 403. The address that a phone brings (`endPt`) is not used, so that a phone can't make the EES call any address.
- **A context has** the client, its applications, the servers they use, their ways of moving, their group (ADR-1057) and the IDs of its subscriptions.
- **Whose it is:** the other EES does not know which token the phone will have. The first one with the ID of the registration has it; only the phone is told that ID.

**Not done.**

- This EES does not bring contexts to others yet; that belongs to the move of an application, next.
- Several contexts in one request (`eecCntxs`, feature EdgeApp_3) are refused. `ueLoc` is not sent.
- Subscriptions don't move; the phone subscribes again. The text gives their IDs only.

**Rejected alternative.** *To use `endPt` of the phone*: it would send a token of this EES to an address that anybody can choose.

**Verified:** `EesContexts.*`; `Ees.AClientComesFromAnotherServerAndGoesToTheNext` with the real program and a scripted second EES. Two real EES were not tried against each other.
