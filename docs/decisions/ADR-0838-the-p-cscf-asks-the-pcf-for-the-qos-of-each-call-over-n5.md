## ADR-0838: The P-CSCF asks the PCF for the QoS of each call over N5 and releases a call that loses it

**Date:** 2026-12-21. **Status:** Proposed.

**Context.** Calls pass through the P-CSCF (ADR-0835), and the PCF, SMF and UPF can give a call its own
voice QoS flow and take it away again (ADR-0745 phase 2, ADR-0837). Nothing asked for one: the P-CSCF
read no SDP and had no N5 client, so every call went on the default QoS flow of the IMS PDU session.
This is step 2 of the voice plan (QoS for calls). TS 29.513, which maps SDP to N5, is not in the
repository; the mapping below follows TS 29.514 V19 (the YAML), RFC 3264 and RFC 6733 and is marked
where it is a choice of ours.

**Decision:**

1. The P-CSCF follows the offers and answers of each call (RFC 3264): an offer in a request is answered
   in its 18x or 2xx; an offer in a response is answered in the PRACK or the ACK; a refused offer
   changes nothing. When an answer has passed, the agreed media of the P-CSCF's own UE and the far end
   become the `medComponents` of TS 29.514: one MediaComponent per "m=" line, `medCompN` its position,
   `medType` from the media name, `fStatus` from the direction attributes (ENABLED, ENABLED-UPLINK,
   ENABLED-DOWNLINK, DISABLED) and REMOVED for port 0, `marBwDl` and `marBwUl` from "b=AS".
2. Each medium over UDP has a MediaSubComponent for RTP and one with `flowUsage` RTCP (port + 1, or
   "a=rtcp"; REMOVED when both ends use rtcp-mux). Each has two filters, one per direction, by the only
   port an SDP names, the one it receives at: "permit out 17 from <far> to <UE> <UE port>" and
   "permit in 17 from <UE> to <far> <far port>" (IPFilterRule, RFC 6733 4.3.1). No symmetric RTP is
   assumed. The UE's address is the one it registered from, whatever its SDP says.
3. The PCF is found through the BSF (`GET /nbsf-management/v1/pcfBindings?ipv4Addr=&dnn=`, TS 29.521),
   with the DNN `ims_dnn`. The first answer creates an application session (`POST app-sessions`) with
   `ueIpv4`, `dnn`, `notifUri`, `suppFeat` "0", `afChargId` (the call's ICID) and the active components;
   each later change sends the whole component map as AppSessionContextUpdateDataPatch (merge patch);
   the end of the call deletes it (`POST .../delete`, retried three times). A 404 to a PATCH creates
   the session anew.
4. The requests are made by `policy_worker_threads` workers, those of one call in order. The SIP side
   never waits for them.
5. If the PCF refuses the media (403), the call is released. If the BSF knows no PCF, or the BSF or PCF
   does not answer, `call_without_qos` decides: true (the default) lets the call go on the default QoS
   flow, false releases it.
6. The PCF's termination request (`{notifUri}/terminate`, TerminationInfo) releases the call (TS 24.229
   5.2.8.1): a call being set up is cancelled onwards and answered 500 with a Reason of 503 (5.2.8.1.1);
   an established one gets a BYE towards the far end with that Reason (5.2.8.1.2), and the application
   session is then deleted (TS 29.514 4.2.5.3). With PDU_SESSION_TERMINATION or UE_ADDR_RELEASE the UE
   cannot be reached and hears nothing. With any other cause it gets a BYE too. That is not in
   5.2.8.1.2, which tells the far end only, but a UE that can still be reached would otherwise keep a call
   up with nobody at the other end.
7. The P-CSCF serves the callback on its own SBI port, `port` (7831), at
   `/callbacks/media-policy/{call}/terminate`. The call's name is a random UUID. The callback needs no
   access token (TS 33.501 13.4.1.0); mutual TLS authenticates the PCF. An unknown call gets 404 with
   the cause RESOURCE_CONTEXT_NOT_FOUND. That this cause fits a 404 is not verified: TS 29.500 table
   5.2.7.2-1 is not in the repository.
8. PCF: a filter's direction comes from its "in" or "out" first, then from the addresses. Before, a
   filter whose two ends had one address (a test with phones on one host) was turned the wrong way.
9. New settings: `port`, `sbi_bind_address`, `self_base_url`, `bsf_base_url`, `ims_dnn`,
   `policy_worker_threads`, `call_without_qos`. New metrics: `pcscf_policy_requests_total` (by
   operation and status), `pcscf_policy_sessions`, `pcscf_calls_released_total` (by cause). Compose and
   Helm publish port 7831; the P-CSCF's compose entry waits for the BSF.

**Verified.** Debug build, locally.

- `PcscfMedia.*` in `tests/integration/test_pcscf_media.cpp`: SDP to components, directions, hold,
  rtcp-mux, "a=rtcp", a refused stream, IPv6 and broken SDP; offers and answers in requests and
  responses.
- `PcscfCallQos.*` there: the policy is asked once per agreed answer and again on hold, the call's end
  ends it; a call that loses its QoS gets BYEs, one being set up is cancelled and answered 500, and a UE
  without its PDU session hears nothing.
- `PcscfCall.ACallGetsItsQosFlowsAndIsReleasedWithThePduSession` in `tests/integration/test_pcscf.cpp`:
  real NRF, HSS, S-CSCF, I-CSCF, P-CSCF, BSF and PCF, a scripted SMF and two phones. The PCF gives the
  caller's PDU session one rule with the four filters; deleting the SM policy releases the call
  towards the callee, the caller hears nothing, and both application sessions are gone. The callee has
  no PDU session and its leg goes on without QoS.
- `PcfMediaPolicy.TheDirectionWordDecidesWhenBothEndsHaveOneAddress` in
  `tests/conformance/test_pcf_media_policy.cpp`.
- The other tests of `pcscf_register_tests` and `pcscf_integration_tests` still pass (30 and 7). The
  full suite and the sanitizers are left to CI.

**Disclosed, not built or simplified.**

- A call does not wait for its QoS flow: the INVITE goes on at once, and a refusal ends the call
  afterwards instead of answering the INVITE 500 (5.2.7.2). Media can start on the default flow.
- A call that loses its QoS is released at once and whole. There is no operator-defined time for the UE
  to take the medium out itself (5.2.8.1.2 item 1), and no release of one medium.
- No event subscription (`evSubsc`): no access network charging information (5.2.7.4), no user
  location in P-Access-Network-Info, no report of a failed resource allocation. Bearer loss arrives
  only as a termination request.
- IPv4 and UDP media only; TCP media (MSRP) and IPv6 get no QoS. No `codecs` (CodecData) and no RTCP
  bandwidth (b=RS, b=RR): the PCF's operator policy sets the bit rates.
- No priority (MPS, MCS), emergency (`servUrn`), sponsored data or PCF-based P-CSCF restoration.
- The SDP passes unchanged: no check against local policy (5.2.8.1.2 item 3), no IMS-ALG.
- The far end gets the BYE through the core; the dialog is forgotten at once, not after the 2xx.
- Application sessions are kept in memory: after a restart of the P-CSCF the PCF keeps them until the
  PDU session ends.

**Rejected alternatives.**

- Holding the INVITE until the PCF answers (5.2.7.2 as written). Rejected for now: it needs the SIP side
  to wait on SBI calls, which the call proxy is built not to do; asking after the answer is what most
  P-CSCFs do in practice. It can come with the event subscription.
- One application session per PDU session for all calls. Rejected: TS 29.514 has one per AF session,
  and ending one call must not touch another.
- Failing every call when the PCF cannot be reached. Rejected as the default: losing voice entirely is
  worse than voice on the default flow. `call_without_qos` false gives that behaviour.
- Assuming symmetric RTP (one filter per medium). Rejected: the far end need not send from the port it
  receives at.
