## ADR-0933: The AMF hands a phone to the AMF that serves its slice

**Date:** 2026-12-27. **Status:** Accepted. The user asked for every gap that the outside review of ADR-0931 leads to, in v0.4.0. This is the
registration with AMF re-allocation of TS 23.502 4.2.2.2.3, the point the review began with, on the AMF's side.

**Context.** An operator may give slices AMF sets of their own. A phone comes first to any AMF, and that one must find the AMF set that serves the
slices the phone may have (TS 23.501 5.15.5.2.1 (A) and (B)). The NSSF names the set since ADR-0931. Our AMF did not ask it, and rejected the slice.

**Decision.** `nfs/amf/src/amf_reallocation.cpp`, step 7(A), the direct way.

- When: after the SECURITY MODE COMPLETE, before the UDM, the PCF or the NSACF hear of the phone. Only when the phone asked for a subscribed slice
  that this AMF does not have, or needs a default one and this AMF has none of them. All other registrations go on as before, without the NSSF.
- N22: the NSSF gets the requested and the subscribed slices and the tracking area, and names the AMF set. If it is the AMF's own set, or
  there is no answer, the phone stays.
- N27/NRF: the AMFs of that set. The NRF now filters by `amf-region-id` and `amf-set-id`; it ignored both before.
- N14: Namf_Communication_N1MessageNotify to the URI for N1 messages of class 5GMM in the target's NF profile, with the whole REGISTRATION REQUEST and
  the registration context: security context, IMEISV, the base station, the phone's number there, its location. The target answers 204, or 403
  when it has no connection with that base station; then the next AMF is asked, and last the phone stays.
- The target goes on where the first AMF stopped. No new authentication. Its first message names the first AMF (Old AMF, TS 38.413 9.3.3.21), so
  that the base station moves the phone's connection.
- If a target breaks off without an answer, the first AMF gives the phone up all the same: two AMFs must never serve it. The phone tries again.
- Settings: `nssf_slices.ask_at_registration` (both roles; on in `config/amf.json`, off without it) and `amf_name`, which must differ between the
  AMFs of a network; it was the same fixed name for all. Both are on the operator screen.

**Verified** on 2026-12-27. `AmfReallocation.*` (6): who goes, what the NSSF is asked, which AMFs are asked, that the context and the location come out as
they went in, and that a damaged one is refused. `AmfReallocationE2E.*` (2), with real NRF, NSSF, UDR, UDM, AUSF, PCF and two AMFs, and a base station with a
connection to each: the REGISTRATION ACCEPT comes from the second AMF with the keys of the first, names the first, and a later SERVICE REQUEST is accepted
there; and a phone whose target has no way to its base station stays and is rejected with cause 62.

**Not done (disclosed).**

- Step 7(B), the way over the base station (REROUTE NAS REQUEST): for a phone without a security context, or when the AMFs cannot reach each other.
- The first AMF hands over the current KAMF; it does not derive a new one for the target (TS 33.501 6.9.6 leaves that to local policy).
- 3GPP access only. A phone that comes from 4G stays, since its sessions would have to move too.
- The allowed slices, the NSI IDs and the rejected slices of the NSSF's answer do not go along; the target decides from the subscription.
- The RRC establishment cause, the UE context request and the AMF UE NGAP ID of the first AMF are left out.
- The notification carries no token (TS 33.501 13.4.1.0). Any NF with a certificate of the operator could send one, as with our other notifications.
- The phone's old registration at the first AMF, if any, ends by the UDM's notice, not at once.
- Tested with the project's own base station. UERANSIM was not tried with two AMFs.

**Rejected alternatives.** To ask the NSSF at each registration: a request more for each phone, and the answer is the same where the AMF has all slices.
To let the target authenticate again: the phone has already taken the new keys into use.
