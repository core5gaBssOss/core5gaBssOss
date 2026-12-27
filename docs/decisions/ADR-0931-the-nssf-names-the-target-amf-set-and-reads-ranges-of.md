## ADR-0931: The NSSF names the target AMF set and reads ranges of tracking areas

**Date:** 2026-12-27. **Status:** Accepted. The user passed on an outside review and gave it priority. Amends ADR-0640, whose two
disclosed gaps it closes.

**Context.** A reviewer read the NSSF at commit 75ec3c72 and reported two faults. Both were checked against the code and TS 29.531 V19.7.0
and both hold:

1. **A registration's 200 named no AMF.** Clause 5.2.2.2.2 step 2a: the content has at least the Allowed NSSAI **and** the target AMF Set or
   the list of candidate AMFs. ADR-0640 had left this out for want of a source.
2. **`taiRangeList` was ignored.** An AMF may report its slices for ranges of tracking areas (table 6.2.6.2.3-1, feature ONSSAI of table
   6.2.8-1). For an area inside a range the NSSF saw no report, fell back to its catalogue and allowed what the AMF does not serve.

The reviewer wrote that more could be found. The rest of the NSSF was read against the same clauses:

| Fault found | Clause | Now |
|---|---|---|
| a slice-info parameter that cannot be read was taken as absent; the answer was about the whole catalogue | TS 29.500 table 5.2.7.2-1 | 400 `OPTIONAL_QUERY_PARAM_INCORRECT` |
| a registration without any allowed slice could get 200 with a Configured NSSAI only | 5.2.2.2.2 step 2a, 2b | 403 `SNSSAI_NOT_SUPPORTED` |
| no `mappingOfNssai` for a PDN connection, no `snssaiInfoRspData` for other purposes | table 6.1.6.2.2-1 | given, with the NSI IDs of the settings |
| `defaultConfiguredSnssaiInd` and `requestMapping` were ignored | tables 6.1.6.2.2-1 and 6.1.6.2.10-1 | read; mapping for subscribers of this network |
| every reported slice was authorized, also one that the network does not have | 5.3.2.2.1 | only slices of the network; 204 when none is left |
| a PATCH with an invalid result got 400 but was stored | RFC 5789 clause 2 | the record stays as it was |
| a PATCH that cannot be applied to a subscription got 404 | TS 29.500 table 5.2.7.2-1 | 400 `INVALID_MSG_FORMAT` |
| notifications looked at `tai` only; the subscription's ranges, AMF set, event and expiry had no effect, and the AMF that made the change was told of it | 5.3.2.3.1, table 6.2.6.2.8-1 | all are read |
| features were not negotiated | TS 29.500 clause 6.6.2 | ONSSAI, SUMOD; RSIPCE, SIOP |
| `Location` of a subscription was no absolute URI | TS29531_Nnssf_NSSAIAvailability.yaml, `{apiRoot}/...` | absolute |

**Decision.** The target AMF (`nfs/nssf/src/target_amf.cpp`) comes from the first of these that serves an allowed slice:

1. the new setting `amf_sets` of a slice in `network_slices`, also on the operator screen;
2. what the AMFs reported for the tracking area, with their `amfSetId`;
3. the AMFs in the NRF for that tracking area (their `amfInfo`), asked again after ten seconds.

- The set that serves most of the allowed slices is named, the requesting AMF's own set first among equals. Where no set is known, the AMFs are
  named in `candidateAmfList`. Never both (table 6.1.6.2.2-1 NOTE 3).
- One AMF serves the phone. An allowed slice that the chosen set does not serve therefore goes to `rejectedNssaiInTa`.
- No AMF serves any of them: 403 `SNSSAI_NOT_SUPPORTED`. The NRF cannot be asked and nothing is known from the last five minutes: 500
  `SYSTEM_FAILURE`. A 200 without an AMF is no longer possible.
- Ranges are read as TS 29.510 defines `TaiRange`: start and end belong to it, TACs of four and six digits are never mixed, a pattern is a regular
  expression. A subscriber without ONSSAI is told single TAIs and no ranges.

**Effect on an existing network.** A registration query gets 403 while no AMF is registered at the NRF, reported or configured. The project's own
AMF asks the NSSF for sessions only, so nothing changes for its phones.

**Verified** on 2026-12-27. `NssfAvailability.*` (6), `NssfTargetAmf.*` (4) and `NssfSelection.*` (14), the first with the reviewer's own example: slice
1 in TA 1 to TA 10, a session for slice 2 at TA 2. `NssfTargetAmfIntegration.*` (4) with the real NRF and NSSF; all four fail with the NSSF before
this change. The nine older integration tests of the NSSF and the one with two networks (N31) pass.

**Not done (disclosed).**

- **Our AMF does not report its slices per tracking area (Nnssf_NSSAIAvailability) and does not ask the NSSF at a registration.** It decides by its own
  settings and the subscription (ADR-0871). So within this project the reports come from tests only. This is the next step.
  (The report is done since, ADR-0932.)
- The table allows `targetAmfSet` "if the NSSF received the Requested NSSAI and the subscribed S-NSSAI(s)"; step 2a asks for it always. We always give it.
- A request with none of the five slice-info parameters is still answered with the catalogue: the specification names no error for it.
- Done in ADR-0934 but for the last three: slices mapped between two networks: `requestMapping` for a visitor gets 403. `restrictedSnssaiList`, NSSRG, NSAG, `targetNssai`, `targetAmfServiceSet` and
  `nrfAmfSet` are not given.
- A deleted report is not notified. Notifications are sent one after the other before the AMF gets its answer.
- Records and subscriptions live in the memory of one NSSF.
- Slice life cycle management (NSMF, NSSMF), which the reviewer also asked for, has no code yet: ADR-0795.

**Rejected alternatives.** To name the requesting AMF's set always: it hides that this AMF may not serve the slice, which is what the query is for. A
200 without the AMF when none is known: that is the fault reported.
