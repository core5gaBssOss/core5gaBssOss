## ADR-0749: AMF serves further PDU sessions while registered and estimates the uplink NAS COUNT from the received sequence number

**Date:** 2026-12-06. **Status:** Accepted (user-approved procedure list, 2026-12-06: "yes, go ahead with the AMF fix").

**Context.** The first end-to-end run of ADR-0745 phase 2 on mastermindAI (2026-12-06, core from the
v0.3.0 voice train, patched UERANSIM from ADR-0747) found two AMF defects:

1. After the first PDU session the UE's state is `Phase::Done`. There, an UL NAS TRANSPORT was tried
   as an SMS (ADR-0486), as a 5GSM message for a PDU session the AMF holds (ADR-0523) and as a
   Deregistration (ADR-0393). A PDU SESSION ESTABLISHMENT REQUEST for a new PDU session ID was none
   of these, so the UE's IMS session (PSI 2, after the internet session PSI 1) never came up. The
   voice pilot (`scripts/e2e-voice/pilot.sh`) needs both sessions on every UE.
2. The AMF checked every secured uplink message against its own counter: the MAC input started with
   `uplink_count & 0xff`, not the message's own sequence number. The UE's unanswered PSI 2 retries
   used COUNT values the AMF never counted, so every later message failed its MAC check. The UE's
   PDU SESSION MODIFICATION COMPLETE was dropped and logged as "DeregistrationRequest MAC
   verification FAILED".

**Decision:**
- TS 24.501 V19.8.0 5.4.5.2.3 a) 1) iii), TS 23.502 V19.9.0 4.3.2.2.1: in `Phase::Done`, an UL NAS
  TRANSPORT with N1 SM information, Request type "initial request" (9.11.3.47, value 1) and a PDU
  session ID with no routing context (`smContextRefs`) goes to the same establishment handler as
  the first session (CreateSMContext). Order in `Phase::Done`: SMS, 5GSM for a held session, new
  PDU session, Deregistration.
- TS 24.501 V19.8.0 4.4.3.1 and 4.4.3.3: `amf::nas::estimate_uplink_count(next_expected, sqn)`
  takes the received sequence number as the low octet and picks the overflow counter so the
  estimate is not below the next expected COUNT. `decode_secured_uplink` checks the MAC over the
  received sequence number and the message with that estimate, and deciphers with it. Every
  decoded outcome carries `uplink_count`; after a valid MAC the caller stores `uplink_count + 1`
  (4.4.3.3: "update its ... locally stored NAS COUNT with the value of the estimated NAS COUNT").
  This applies to SMS, the 5GSM relay, establishment, RegistrationComplete, Deregistration and
  Service Request. For Service Request the persisted Valkey COUNT is raised too
  (`UeSecurityContextStore::advance_uplink_count`).
- The last-resort log line in `Phase::Done` now says the message was not handled, instead of
  reporting a Deregistration MAC failure for any message.

Verified:
- `NasCodec.EstimatedUplinkCountTakesTheReceivedSequenceNumber`,
  `NasCodec.DecodeUlNasTransportVerifiesAMessageAheadOfTheStoredCount` and
  `NasCodec.DecodeUlNasTransportRejectsAReplayedMessage`: conformance_tests `NasCodec.*` 34/34
  passed.
- `PduSessionEstablishment.ASecondSessionWhileRegisteredIsEstablished` (a second session at COUNT
  3, then a release request that skips COUNT 4): integration_tests filter
  `PduSessionEstablishment.*:PduSessionRelease.*:AmfDeregistration.*:AmfInitialContextSetup.*`
  9/9 passed. These are targeted filters, not a full ctest.
- End to end on mastermindAI with the patched UERANSIM: both PDU sessions up (uesimtun0 10.45.0.1,
  uesimtun1 10.46.0.1); an AF voice session on the IMS session reached the UE as a PDU SESSION
  MODIFICATION COMMAND, and the UE's COMPLETE reached the SMF ("PDU SESSION MODIFICATION COMPLETE
  for smContextRef smctx-2").

Disclosed, not done:
- "initial request" for a PDU session ID the AMF already holds (5.4.5.2.5 abnormal case), and the
  request types existing PDU session, emergency and MA PDU, still fall through to the last-resort
  log line.
- `advance_uplink_count` is read-then-write, not atomic. Two Service Requests for one TMSI at once
  are not expected.
- Uplink COUNTs of messages processed in `Phase::Done` are still not persisted to Valkey (unchanged
  from before). A later Service Request recovers through the estimate as long as the UE is fewer
  than 256 messages ahead.
- Found in the same run, not part of this ADR: the SMF answers the PDU Session Resource Modify
  Response (UpdateSMContext PDU_RES_MOD_RSP) with 500, so the new voice QoS flow is not installed
  on the UPF. That is a separate SMF change.

**Rejected alternatives.**
- Keep the AMF counter and count every received message, even ignored ones: still wrong for a
  message lost before it reaches the AMF, and not what 4.4.3.1 specifies.
- Allow the estimate to fall below the stored COUNT (4.4.3.1 permits it only when the receiver can
  guarantee the message was never accepted): this AMF keeps no record that could guarantee it, so
  the higher estimate is chosen, which also rejects replays (4.4.3.2).
- Move further PDU sessions into the 5GSM relay (`try_relay_uplink_sm`): that function serves
  sessions the AMF already holds (5.4.5.2.3 i)); a new session needs SMF selection and
  CreateSMContext, which the establishment handler already does.
