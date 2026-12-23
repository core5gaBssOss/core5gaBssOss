## ADR-0851: The SMF tells the CHF the networks, the radio and the UPF of a session

**Date:** 2026-12-23. **Status:** Proposed.

**Context.** The CHF can price by `roaming`, `servingCNPlmnId`, `hPlmnId`, `ratType` and `uPFID`
(ADR-0303, ADR-0305), but the SMF sent only the PDU session ID, the DNN and the S-NSSAI (ADR-0753). Such
prices worked with a hand-made request and never with a real session. Found while planning the v0.4.0
qualification run.

**Decision:** On every N40 request (Create, Update, Release) the SMF sends, as TS 32.291 names them:

| Field | From |
|---|---|
| `servingCNPlmnId` | the AMF's `servingNetwork` (TS 29.502 SmContextCreateData) |
| `hPlmnId` | the longest entry of `home_plmns` in `config/smf.json` that starts the IMSI |
| `ratType` | the AMF's `ratType`; the AMF now sends NR or EUTRA from the cell in the NGAP User Location Information |
| `uPFID` (in each MultipleUnitUsage) | the UPF's NF instance ID from the NRF discovery |

A value the SMF does not know is left out, so a price scoped on it does not match. `home_plmns` lists the
operator's own network and its roaming partners: a SUPI does not say whether its MNC has two or three
digits.

**Not done (disclosed).**

- `ratType` is the one at session start. A handover to another radio is not reported (the "RAT type
  change" trigger of TS 32.255).
- This SMF uses one UPF, so `uPFID` is the same for all its sessions.
- The AMF serves one configured-in-code PLMN; home-routed roaming (a visited and a home SMF) is not built.

**Rejected alternatives.** Guessing a two-digit MNC: wrong for every network with three digits, and the
error would be a wrong price. Sending NR always: wrong behind an ng-eNB.
