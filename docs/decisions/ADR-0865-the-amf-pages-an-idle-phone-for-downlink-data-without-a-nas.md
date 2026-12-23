## ADR-0865: The AMF pages an idle phone for downlink data without a NAS message

**Date:** 2026-12-23. **Status:** Accepted. Closes gap NET-03 of ADR-0860. Adds to ADR-0656 (paging) and ADR-0863
(UPF buffering).

**Context.** The first run of the whole chain with a phone failed. The UPF kept the packets and reported them, and the
SMF asked the AMF to reach the phone. The AMF answered 400 "Missing binary part" and did not page. It required an N1
message in every N1N2MessageTransfer. For downlink data there is none: the SMF sends only the N2 SM information
(TS 23.502 V19.9.0 4.2.3.3 step 3a), and both parts are optional in `N1N2MessageTransferReqData` (TS 29.518). The unit
tests of each side passed, because no test joined them.

**Decision.**

1. The AMF accepts N2 SM information without an N1 message, for an idle and for a connected phone. A request with
   neither gets 400 `INVALID_MSG_FORMAT`. An N1 message that is announced but missing from the body still gets 400.
2. Without an N1 message, the NGAP PDU SESSION RESOURCE SETUP and MODIFY REQUEST carry no NAS-PDU (optional, TS 38.413
   9.2.1.1 and 9.2.1.5), and the downlink NAS COUNT does not move.
3. If the phone's own Service Request already sets up the session it was paged for, the stored N2 information is not
   sent again: a second setup of the same session is an error at the gNB.
4. A stored PDU_RES_MOD_REQ is not turned into a setup request when an idle phone answers: only its NAS message is
   sent. Before, it went out as a setup request with a modification's contents.

**Not done (disclosed).**

- The SMF accepts a PDU session when no UPF is associated: the phone gets an Accept but no user plane. Found during
  this run; not changed here.
- For point 4, the changed QoS reaches the gNB only when the SMF next sets up the session's radio resources.
- The run has one phone and simulators for phone and gNB (UERANSIM 3.4.0), on one machine. No commercial phone or gNB.

**Verified (2026-12-23).**

- `scripts/test/idle-phone-in-containers.sh`: real NRF, UDR, UDM, AUSF, PCF, SMF, AMF and UPF, a UERANSIM phone and
  gNB, and a data-network host, in containers. Three times the phone goes idle, five packets come from the data
  network, the phone wakes because it was paged, and all five are answered, each once. The first answer took 4.6 to
  17 ms. The script fails if something else woke the phone. Before the fix it failed in round 1.
- `AmfNgapTestGnb.N2InformationAloneAnIdleUeIsPagedForSetsUpItsSession` and
  `AmfInvalidParams.ATransferWithNeitherN1NorN2IsRefused` run in CI.

**Rejected alternatives.** An empty N1 message from the SMF: not what TS 23.502 step 3a describes, and the phone would
get an empty NAS transport.
