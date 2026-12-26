## ADR-0917: The PCF of a session tells the PCF of its UE: N43

**Date:** 2026-12-26. **Status:** Accepted. Reference point N43, step 8 of the N1 to N100 program.

**Context.** A UE has a PCF for its access, and each PDU session has a PCF of its own. They may be two different ones. An operator wants
the radio priority of a phone to depend on its sessions, for example another frequency layer while it has a gaming session. Only the PCF
of the session knows about the session, and only the PCF of the UE may change the access policy.

**The procedures.** TS 23.502 clause 4.16.14.2; TS 29.507 V19.8.0 clauses 4.2.2.2 and 4.2.4.2, feature 10 AMInfluence; TS 29.512, feature
59 AMInfluence; TS 29.514 clause 4.2.5.22. For the gNB, TS 38.413 UE CONTEXT MODIFICATION (procedure code 40) and Index to RFSP (id 31).

**Decision.**

- New PCF setting `access_policies`: a list of sessions (DNN and slice), each with an RFSP index, and `default_rfsp`. The first session of
  the list that the UE has counts. The list is empty by default, and then nothing changes. The operator screens have the setting.
- The PCF of the UE gives the AMF its callback address and the sessions it wants to hear of (`pcfUeInfo`, `matchPdus`).
- The AMF passes the address to the SMF for those sessions only, and the SMF passes it to the PCF of the session.
- The PCF of the session reports the begin and the end (`PduSessionEventNotification`). It does so away from the request of the SMF, and
  asks twice more when there is no answer.
- The PCF of the UE sends the AMF a new RFSP index only when it changes. When the last such session ends, it goes back to the index that
  the AMF had sent, or to `default_rfsp`.
- The AMF now has a receiver for the PCF's updates, with an address per UE. It tells the gNB of a connected UE at once. An idle UE gets
  the index with its next INITIAL CONTEXT SETUP REQUEST.
- The two UE CONTEXT MODIFICATION message types use the container of ADR-0031 in the NGAP definition, which changes nothing on the wire.

**Verified** on 2026-12-26. `AmfAccessPolicy.TheRadioPriorityFollowsThePhonesSessions` with a real NRF, UDR, UDM,
AUSF, PCF, SMF and AMF and a test gNB: a session starts (index 7), the phone is idle and comes back (7 again), the session ends (3).
There one PCF has both roles and calls itself over HTTP. `PcfAccessPolicies.*`, `PcfAccessPolicySettings.*`, `PcfOfTheSession.*`,
`PcfNotifier.*` and `AmfAmPolicy.*` (10). Not run: two separate PCFs, and a real phone or gNB.

**Not done (disclosed).**

- Our AMF does not read the subscribed RFSP index at the UDM, so it sends the PCF none, and `default_rfsp` counts.
- The way through the BSF (TS 23.502 clause 4.16.14.2.2) and reports about detected applications.
- A session that already exists when the PCF's rules change is not reported.
- The AM policy associations and their sessions are in the memory of the PCF. After a restart of the PCF they are gone.
- The AMF has no receiver for the termination of a policy association by the PCF. Our PCF never sends one.
- The RFSP index is not taken along in a handover, and it is not limited in time (`rfspValTime`).

**Rejected alternative.** One PCF that looks up its own sessions: it works only while the same PCF serves the UE and all its sessions.
