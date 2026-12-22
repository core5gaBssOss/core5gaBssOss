## ADR-0843: The SMSF sends MO SMS to the SMS-IWMSC over Niwmsc_SMService and returns the SC's report to the UE

**Date:** 2026-12-22. **Status:** Proposed.

**Context.** Step 5a-2 of the N1-N100 program: the second of three SMS PRs (UDM ADR-0842 merged
as #285, this SMSF PR, then the SMSC NF that is SMS-SC, SMS-IWMSC and SMS-GMSC). Since ADR-0486
the SMSF answered every SMS-SUBMIT with an RP-ERROR (#38 + SMS-SUBMIT-REPORT, TP-FCS 0xC2),
because there was no SMS-IWMSC; an RP-ACK would have claimed a Service Centre took the message.
TS 23.540 V19.2.0 5.2.2 gives the SBI path: the SMSF discovers the SMS-IWMSC at the NRF (step
2a), sends Niwmsc_SMService_MoForwardSm (step 3), and the delivery report comes back in the 200
(step 5); 5.2.3 and table 5.3.2-2 map the SMS-IWMSC's errors to RP-Causes. Stage 3 is TS 29.579
and `TS29579_Niwmsc_SMService.yaml` (`POST {apiRoot}/niwmsc-smservice/v1/mo-sm-infos/{supi}/sendsms`,
multipart/related, `SmsData` / `SmsDeliveryData`), which was not yet in the codegen list.

**Decision:**

- `TS29579_Niwmsc_SMService.yaml` joins `libs/sbi-generated`. It defines `SmsData` and
  `SmsDeliveryData` as `TS29577_Nipsmgw_SMService.yaml` does, so by ADR-0017 both now carry their
  file tag: `SmsData_Niwmsc_SMService` / `SmsDeliveryData_Niwmsc_SMService` and
  `SmsData_Nipsmgw_SMService` / `SmsDeliveryData_Nipsmgw_SMService`. The NEF, the SMSF and
  `test_smsf_dtos.cpp`, which used the Nipsmgw types, are renamed to match (no behaviour change).
- With `forward_to_iwmsc` (on by default), an RP-DATA [SMS-SUBMIT / SMS-COMMAND] gets only the
  CP-ACK at once; the AMF's UplinkSMS is still answered SMSF_ACCEPTED. A worker
  (`nfs/smsf/src/iwmsc_forwarder.*`) discovers the SMS-IWMSC (`target-nf-type=SMS_IWMSC`,
  `service-names=niwmsc-smservice`, token scope `nnrf-disc`), takes a token for
  `niwmsc-smservice` towards `SMS_IWMSC`, and POSTs `SmsData` with the UE's CP-DATA, as received,
  as the `application/vnd.3gpp.sms` part.
- The 200's `SmsDeliveryData` binary part is read as the CP-DATA reply carrying the SC's RP-ACK
  or RP-ERROR (network -> MS), the same reading of TS 29.579 6.1.6.5.2 ("may encode e.g. CP-DATA,
  CP-ACK, CP-ERROR") that the SMSF's MtForwardSm already uses (ADR-0486, `mt_sms.hpp`). It must be
  an RP-ACK / RP-ERROR with the RP-DATA's RP-MR; the SMSF sends it to the UE in a CP-DATA reply to
  the UE's TI, as the last message (`lastMsgIndication`).
- Errors (TS 23.540 table 5.3.2-2): no answer or an unspecified 4xx/5xx -> #38; 400
  SMS_PAYLOAD_MISSING / SMS_PAYLOAD_ERROR -> #99; 403 FACILITY_NOT_SUPPORTED -> #69,
  UNKNOWN_SERVICE_CENTRE_ADDRESS -> #1, SERVICE_CENTRE_CONGESTION -> #42, USER_NOT_SERVICE_CENTER
  -> #28, INVALID_SME_ADDRESS -> #21; 504 UNREACHABLE_SMS_SC is the timeout row, #38. A 200 that is
  not a usable report is also #38. These RP-ERRORs carry no RP-User-Data.
- No SMS-IWMSC found (none registered, discovery failed): the old RP-ERROR of ADR-0486, which is
  5.2.2 step 2b's "fallback to legacy" for a network with no MAP/Diameter path.
- Bounded: `workers` threads (default 4) and a queue of `max_queued` jobs (default 256); past it
  a job is answered at once with RP-ERROR #42 Congestion. The SMS-IWMSC base URL is cached for
  `discovery_cache_seconds` (default 60).
- Configuration (all optional, in `mo_sms.iwmsc` of `config/smsf.json`): `enabled` (default
  true), `base_url` (skips discovery), `discovery_cache_seconds`, `workers`, `max_queued`. They are
  not added to `config/` in this PR: the defaults are the shipped behaviour, and the generated lab,
  Helm and GUI configs (and the `cross-area` label they bring) follow with the SMSC PR, which is
  the first to need a value set.
- The LI SMSReport (TS 33.128 6.2.5.3) is raised for the reply that is actually sent, after the
  AMF has taken it, as before.

**Disclosed simplifications / not conformant yet:**

- SMS-IWMSC selection is the first profile the NRF returns: no use of step 2a's optional
  SUPI / GPSI / location / SC-address parameters or of `IwmscInfo` (`msisdnRanges`,
  `supiRanges`, `scNumber`).
- The SMSF holds no MO transaction state: a delivery report arriving after the UE's TR1M expiry is
  still relayed. No TR1N-style timer of its own beyond the HTTP client's timeout.
- RP-SMMA (memory available) is still answered with the RP-ERROR: sending it on as
  `Nudm_UECM_Update` with `ueMemoryAvailableInd` (which ADR-0842's UDM now notifies on) is a
  separate change.
- Nothing is persisted: a queued MO SMS is lost on SMSF restart.

**Tests.**

- `tests/conformance/test_smsf_mo_sms.cpp`: a forwarded SUBMIT gets only the CP-ACK and keeps the
  fallback; SMMA and a malformed TPDU are not forwarded; every row of table 5.3.2-2; the SC's
  report becomes the RP reply in a CP-DATA reply to the UE's TI; a wrong RP-MR, an RP-DATA and a
  CP-ACK are refused as reports.
- `tests/conformance/test_smsf_dtos.cpp`: Niwmsc `SmsData` / `SmsDeliveryData` against the YAML
  shape (smsPayload required).
- `tests/integration/test_smsf_mo_iwmsc.cpp` (`smsf_mo_iwmsc_integration_tests`): the real smsf
  and nrf, an SMS-IWMSC stand-in registered at the NRF and an AMF stand-in. Covers discovery, the
  token, the path, and the UE's CP-DATA unchanged, with the SC's RP-ACK reaching the UE; 403
  SERVICE_CENTRE_CONGESTION giving RP-ERROR #42; and no SMS-IWMSC giving the fallback #38.

**Verified (2026-12-22, local build of this branch):** `conformance_tests` SMSF/SMS filters (20
tests), `smsf_mo_iwmsc_integration_tests` (3), `li_smsf_e2e_integration_tests` (4, which now take
the no-SMS-IWMSC fallback) and the `*Smsf*:*Sms*:*Nef*` filter of `integration_tests` (54) pass. A
mutant with forwarding off fails both forwarding integration tests and passes the fallback one.
Full CI not yet run.

**Rejected alternatives.**

- *Send only the RPDU (RP-DATA) as the binary part*: TS 29.579 names CP-layer messages as the
  example content, and the SMSF's MtForwardSm already carries CP-DATA; two readings in one NF
  would be worse than one disclosed reading.
- *Answer the AMF's UplinkSMS only after the SC answers*: it would hold the AMF's request (and a
  server thread) for the SC's round trip; the CP-ACK must go to the UE at once anyway.
- *Keep the RP-ERROR and wait for the SMSC PR*: the SMSC could then not be tested phone to phone
  when it lands, which is why the user put this PR before it.
