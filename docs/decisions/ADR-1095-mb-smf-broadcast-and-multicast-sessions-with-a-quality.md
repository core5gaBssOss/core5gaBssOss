## ADR-1095: MB-SMF: broadcast and multicast sessions with a quality

**Date:** 2027-01-02. **Status:** Accepted (point 3 of ADR-1024, step B of five that the user approved).

**Context.** After the identity of a group (ADR-1094) an application makes a session: what is sent, where, when, and with which quality (TS 23.247 V19.3.0 7.1.1.2 to 7.1.1.7). The NEF had the API for it (`/3gpp-mbs-session`, TS 29.522 4.4.29.3) and only kept the documents. The PCF kept requests for a policy and decided nothing.

**Decision.** The MB-SMF serves `Nmbsmf_MBSSession` (TS 29.532 V19.3.0 5.3.2.2 to 5.3.2.8), the NEF uses it, and the PCF decides.

- **A session** has a group identity or a multicast address, an area of tracking areas or cells, a service type, and a start and an end. The MB-SMF gives it an identity when asked. A session with an address alone gets a hidden one, which the MB-SMF renews by itself.
- **The area** is made smaller to what the MB-SMF serves, and the maker hears of it. Through the NEF this happens only for an application that understands it (feature ReducedMbsServArea); any other gets `MBS_SERVICE_AREA_TOO_LARGE`.
- **One programme, several areas.** Parts of a location dependent session share the identity and have a number for each area. Two parts may not overlap, also when one names cells of a tracking area of the other.
- **Frequency areas.** A broadcast session gets the IDs (FSA) of the operator's table for its area, if the application names none.
- **Quality.** The application names a quality of the operator (`qosRef`), a kind of media, or a 5QI with rates. The operator's table `mbs_qualities` turns that into rules with 5QI, rates and priority; `mbs_session_max_mbit_per_s` limits a session. What is unknown or too much is refused with the cause of the standard.
- **With and without a PCF.** `policy_control` is `pcf` or `own`. With `pcf` the MB-SMF finds a PCF at the NRF for each new session, and without an answer there is no session. With `own` it decides by the same rules from its own table. Both use one library, `libs/mbs-policy`.
- **The PCF** now also refuses in `Npcf_MBSPolicyAuthorization`, and gives the MB-SMF the policy of a service that was authorized there before.
- **The end.** A session ends when its maker releases it, at its `terminationTime`, or with its group identity. Who subscribed hears of the last one; such news waits until the subscriber took it, also over a restart.
- **Kept in Valkey:** sessions and subscriptions. Tables, limits and intervals are typed settings on the operator screens. The qualities count at once, for sessions that are made or changed after.
- **Money.** The product is "Broadcast session": one price for each session that an application asks for, rating group 29.

**Rejected alternatives.**

- *The NEF asks the PCF itself* (7.1.1.3, steps 11 to 18). The standard leaves it to configuration. Then two functions must undo their work when one of them refuses.
- *Go on without a policy when the PCF does not answer.* Then nobody has checked the rate.
- *A notification helper of its own.* The one of the SEAL server moved to `libs/ue-tracking` and serves both.

**Limits.**

- Nothing is sent yet. A session is known in the MB-SMF and the PCF only: the AMF and the base stations are step C, the user plane is step D. Until then an asked ingress address is missing in the answer, and nobody hears `BROADCAST_DELIVERY_STATUS` or `INGRESS_TUNNEL_ADD_CHANGE`.
- No phone joins a multicast session (left out, as approved). So keys of a session (`mbsSecurityContext`) are refused, `/contexts` is not served, and the NRF is not told which sessions there are.
- The NEF keeps sessions in memory, as all of its documents. After its restart an application cannot change its old sessions. They end with their group identity or at their `terminationTime`; one with only an address and no end stays until someone releases it at the MB-SMF.
- The PCF keeps its policies in memory, too. After a restart of the PCF a change of the quality of an older session fails.
- Permissions are the operator's table, not entries of the UDR. The BSF is not used: with several PCFs the parts of a session may go to different ones.
- A session without a service description gets no quality. A geographical area is refused, as in ADR-1094. An identity of another MB-SMF is not taken.

**Verified.** `mbsmf_tests`: 20 of 20, among them `Mbsmf.AnApplicationHasASessionWithAQuality` with the real NEF, MB-SMF, NRF and PCF. `seal_tests` (41, the mailbox moved), `nef_charging_integration_tests` (11) and the five tests of the policy APIs of the PCF and of the causes of the NEF pass. The live settings test passes with 135 checks.
