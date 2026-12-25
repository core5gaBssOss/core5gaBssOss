## ADR-0903: A phone that comes from another AMF keeps its registration and its sessions (N14)

**Date:** 2026-12-26. **Status:** Accepted. Reference point N14, step 8 of the N1 to N100 program.

**Context.** The AMF answered the N14 operation UEContextTransfer from its own store, without a check of who asks, and never called it.
A phone that moved to another AMF was refused there: it had to register again, and its PDU sessions were lost.

**The procedures**, TS 23.502 clause 4.2.2.2.2 steps 4, 5 and 10; TS 29.518 clauses 5.2.2.2.1 (UEContextTransfer) and 5.2.2.2.2
(RegistrationStatusUpdate); TS 29.510 clause 5.3.2.2 (discovery of an AMF by its GUAMI).

**Decision.**

- The AMF registers at the NRF with its region, set, GUAMI and services; the NRF answers the discovery parameter `guami`. So the new AMF
  finds the old one by the 5G-GUTI of the phone, without a setting.
- The new AMF sends the old one the phone's REGISTRATION REQUEST. The old AMF verifies its integrity protection with the phone's own keys
  and gives the context only then: 403 INTEGRITY_CHECK_FAIL if it does not verify, 404 CONTEXT_NOT_FOUND for an unknown phone.
- The new AMF goes on with the received KAMF, algorithms and NAS COUNTs, without a new authentication, and gives a 5G-GUTI of its own. It
  counts the phone at its slices, registers at the UDM, tells the SMF where to reach it from now on, and makes a new AM policy association.
- With the status TRANSFERRED the old AMF ends its N2 connection and forgets the phone. The PDU sessions stay.
- If the old AMF is not found, does not answer or refuses, the phone gets a REGISTRATION REJECT with 5GMM cause #9 and registers from the
  beginning. At the old AMF nothing changes.
- Setting `context_transfer` of the AMF: `enabled` and `timeout_ms`.

**Verified** on 2026-12-26: `AmfUeContextTransfer.*`; `NrfDiscoveryFilter.AnAmfIsFoundByItsGuami`; end to end with two real AMFs, each
with a gNB (`ChangeOfAmf.*`): a forged request is refused and the phone loses nothing; the real one is accepted by the second AMF with the
next NAS COUNT, the PDU session is set up there, the first AMF releases its connection, and the phone deregisters at the second AMF.
That test found that the old AMF sent the COUNT it reserves for a restart in place of the next one; corrected.

**Not done (disclosed).**

- Only between AMFs of one PLMN, and only for a mobility or periodic registration update. An initial registration with the 5G-GUTI of
  another AMF is answered as before, with an authentication.
- The old AMF gives its KAMF as it is. It does not derive a new one (TS 33.501 clause 6.9.3), so it knows the keys the new AMF uses.
- No handover between AMFs: CreateUEContext and RelocateUEContext stay stubs. `MOBI_REG_UE_VALIDATED` is not supported.
- Event subscriptions, subscriptions at the NWDAF, the radio capability and trace data are not transferred.
- The SMS registration at the SMSF stays with the old AMF if the phone does not ask for SMS at the new one.
- Two AMFs need a different set ID or pointer, and a Valkey database each.
- Not run with the phone simulator, in Compose or in Helm.

**Rejected alternatives.** One store for all AMFs: every AMF would hold the keys of every phone, and AMFs of another vendor could not take
part. The addresses of the other AMFs as a setting: the NRF knows them already.
