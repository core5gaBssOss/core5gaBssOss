## ADR-0896: The AMF registers at the UDM, and the network can deregister a phone

**Date:** 2026-12-25. **Status:** Accepted. Reference point N8, step 7 of the N1 to N100 program.

**Context.** The AMF read the slices of a subscriber at the UDM but never told it that it serves the phone. So the UDM knew no AMF, and
the procedures that need one (reachability, location, the notice to an old AMF) had nothing to work with. Nothing in the network
could end a registration. The UDM had the operations, with five deviations from TS 29.503: it told no AMF anything, it removed a
registration instead of marking it, any AMF could change it, a missing PEI erased the known one, and the answer to a change was 200
with the document instead of 204.

**The procedures.**

1. Registration, TS 23.502 4.2.2.2.2 step 14a: the AMF registers at the UDM after the equipment check, before the slices.
2. Purge, TS 29.503 5.3.2.4.2 and 5.3.2.4.3, after the phone has deregistered or its registration was refused.
3. Another AMF registers, step 14d: the UDM tells the old one, which forgets the phone without a message to it.
4. Network-initiated deregistration, 4.2.2.3.3 and TS 24.501 5.5.2.3: the operator ends the registration at the UDM (`dereg-amf`),
   the UDM tells the AMF, the AMF tells the phone, again every T3522 and five times at most, and releases the connection.

**Decision.**

- AMF setting `udm_registration`: `enabled`, `no_answer` (`allow` or `reject`), `timeout_ms`, `t3522_ms`. On in the shipped
  configuration, off when the key is missing, so an AMF with an old file goes on as before.
- A refusal of the UDM is told to the phone with the 5GMM cause of TS 29.524 table 4.4.2.1-1. Where the table leaves a choice, the
  AMF takes #15 for a RAT or access that is not allowed (#72 over non-3GPP access) and #13 for roaming.
- Each registration has a callback address of its own. A notice for an earlier one gets a 404 and ends nothing.
- What is needed to end a registration (5G-TMSI, slices, policy association, SMS) is kept in the UE context, which survives a
  restart of the AMF. So an idle phone, or one that came back on another connection, is ended completely as well.
- Every end of a registration now also gives back the places in the slices at the NSACF and ends the SMS at the SMSF; before, both
  stayed. A phone that registers anew no longer leaves its old policy association at the PCF.
- The work for one phone runs on its own queue, so nothing else of it is under way at the time.
- The UDM sends its notices from workers, repeats them, and no request waits for an AMF: setting `amf_deregistration_notice`. It now
  follows TS 29.503 in the five points above.
- A lawful interception record of such an end names the network as its initiator (TS 33.128 6.2.2.2.3).

**Verified** on 2026-12-25: the unit tests, among them 7 new ones; 7 new integration tests of the AMF with the real UDM (known until the
phone deregisters, withdrawn, ended before the registration was complete, no answer to five requests, another AMF, a late notice, a
refusal) and one of the notice that is repeated; the whole integration suite. ThreadSanitizer reports nothing on the tests of
registration, deregistration and the UDM. `scripts/test/deregistration-in-containers.sh` with UERANSIM's phone: it was told,
registered again and had traffic; after the second end it stayed away.

**Not done (disclosed).**

- The end of a customer's contract in the BSS does not call `dereg-amf` yet. The operator, or a program, has to.
- The registrations at the UDM are in its memory. After a restart it knows an AMF again when the phone next registers.
- An idle phone is not paged to be told. It learns of it from the refusal of its next request.
- The DEREGISTRATION REQUEST has no 5GMM cause, so a phone whose subscription has ended may try again; its authentication decides.
- Not sent: backup AMFs, P-CSCF restoration and data restoration addresses, `ueReachableInd`, the supported features.
- The AMF does not take `UE_REGISTRATION_AREA_CHANGE` further than keeping the sessions: moving a phone's context to another AMF is
  N14, not built. Two registrations at a time, one over each access, are not possible either.
- Notices that wait when the UDM stops are lost. A slow peer delays the end of the connection, not the message to the phone.
- A deregistration by the phone before it ever had a session is still ignored, as before.
- UERANSIM's phone asks for its sessions too early after such an end and repeats that only after its T3580 of 16 s.

**Rejected alternatives.** One callback address for the AMF, or one for each phone: a late notice would end a newer registration.
Remove the registration at the UDM on `dereg-amf`, as before: the purge of the AMF then finds nothing, and TS 29.503 5.3.2.9.2 wants
the notice. Page an idle phone to tell it: allowed, but the refusal of its next request does the same without the paging.

**Also fixed.** The AMF did not always wait for the threads of its base stations when it stops: a thread that had just begun was not
counted, and after 5 s it went on without the others. They then used stores that were gone. It now waits for each of them; their
calls to other NFs have a time limit. ThreadSanitizer had reported it in CI without failing a test.
