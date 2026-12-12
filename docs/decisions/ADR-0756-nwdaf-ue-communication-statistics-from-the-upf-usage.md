## ADR-0756: NWDAF UE_COMMUNICATION statistics from the UPF usage reports collected per SUPI through the SMF

**Date:** 2026-12-11. **Status:** Proposed.

**Context.** UE_COMMUNICATION is the third PR of the three-PR order the user approved on
2026-12-03 (UPF ADR-0661, SMF ADR-0662, NWDAF). The procedure list for this part was approved on
2026-12-07 ("approved"), with three choices: (a) a communication is defined from the usage
measurements ("usage-based communication"); per-SUPI collection starts when a consumer subscribes;
the NWDAF subscribes at the SMF directly, not through the DCCF (the DCCF answers
SUBSCRIPTION_CANNOT_BE_SERVED for an SMF UPF_EVENT source). The first implementation, done that day,
was never committed and was lost when mastermindAI rebooted on 2026-12-09. This ADR records the
redo of 2026-12-11.

Stage 2 is TS 23.288 V19.7.0 6.7.3 (local copy specs/3gpp/TS_23.288_j70.txt, gitignored): Table
6.7.3.2-1 takes "UE communication (1..max)" (start, stop, UL/DL rate, traffic volume) from the UPF.
6.7.3.4 step 2c subscribes via the SMF "to UPF information on SUPI", and in step 2f the UPF
provides the data to the NWDAF. The output is Table 6.7.3.3-1 (statistics). Shapes are from
TS29520_Nnwdaf_EventsSubscription.yaml `UeCommunication`, `TrafficCharacterization`, `UeCommReq`
and `UeCommOrderCriterion` (R19).

**Decision:** Pure logic in `nfs/nwdaf/src/ue_communication.{hpp,cpp}`; routes, collection
thread and wiring in `main.cpp`.

1. **Collection (6.7.3.4 step 2c).** A thread runs every `ue_communication.report_period_seconds`
   (default 10). Each SUPI that a stored UE_COMMUNICATION subscription targets gets one
   Nsmf_EventExposure subscription at `smf_base_url`: `supi`, `notifMethod` PERIODIC, `repPeriod`,
   and `eventSubs` = UPF_EVENT with `upfEvents` [{USER_DATA_USAGE_MEASURES, VOLUME_MEASUREMENT,
   PER_SESSION}]. The `notifUri` is this NWDAF's `/nwdaf-inbound/v1/ue-comm`. The SMF relays it to
   the UPF of each of the SUPI's sessions (ADR-0662), and the UPF notifies the NWDAF directly
   (step 2f, TS 23.502 4.15.4.5.2 step 5).
   - One replica holds each SUPI's SMF subscription: the collection record `smf_ue_comm:<supi>`
     (SET NX) with the SMF's Location (new `CollectionStore::put_collection`).
   - When no subscription targets the SUPI any more, the holder DELETEs the SMF subscription and
     drops the record. A refused or unanswered create is retried on the next pass.
2. **Inbound.** `POST /nwdaf-inbound/v1/ue-comm` takes TS 29.564 NotificationData. Every
   USER_DATA_USAGE_MEASURES item that names a SUPI goes onto the `upf_ue_comm` timeline verbatim,
   with 204. No OAuth2 (TS 33.501 13.4.1.0).
3. **Communications.** Per PDU session (UE IPv4 + the UPF subscription's `startTime` + DNN +
   S-NSSAI; the items carry no PDU Session ID), the reports are sorted by `timeStamp`.
   - The first report is the baseline: the URR counts from the session's start, so earlier traffic
     is attributed to no communication.
   - A report whose UL or DL octets grew opens a communication at the previous report's time, or
     extends the open one. A report with no growth closes it. A communication still active at the
     last report stops there.
   - A count that went down (URR re-created) counts from zero.
4. **Statistics (Table 6.7.3.3-1).** The communications that start in the Analytics target period
   and match the `dnns`/`snssais` filters are grouped per traffic characterization (DNN, S-NSSAI).
   Each group is one `UeCommunication`:
   - `ts` / `tsVariance`: mean and variance (s²) of the start times;
   - `commDur` / `commDurVariance`: mean and variance of the durations;
   - `trafChar` {dnn, snssai, ulVol, ulVolVariance, dlVol, dlVolVariance} in octets;
   - `perioCommInd` true, with `perioTime` and `perioTimeVariance`, when there are 3 or more
     communications and the standard deviation of the intervals between starts is at most
     `ue_communication.periodic_max_cv` (default 0.1) of their mean; otherwise false.
   - Order: by start time ("provided by order of time", 6.7.3.3), or by `ueCommReqs[0]`
     START_TIME/DURATION, ASCENDING/DESCENDING. Then `maxObjectNbr`.
5. **Serving.** Nnwdaf_AnalyticsInfo (`ueComms`) and Nnwdaf_EventsSubscription notifications,
   through the shared `compute()`. With no communication in the period, a notification carries
   `failNotifyCode` UNAVAILABLE_DATA, as UE_MOBILITY does. The NRF profile's `eventIds` lists
   UE_COMMUNICATION, and the analytic is computed, only when `smf_base_url` is configured.
6. **Refused with 400** (OPTIONAL_QUERY_PARAM_INCORRECT on AnalyticsInfo, OPTIONAL_IE_INCORRECT on
   subscriptions, naming `tgt-ue`/`tgtUe` or `event-filter`/`appIds`): a target other than exactly
   one SUPI, and any `appIds`.

Disclosed simplifications, stubs and non-conformance:

- **Statistics only.** No predictions (Table 6.7.3.3-2), no `confidence`. A target period in the
  future is clipped to now.
- **One SUPI only.** No group targets (Internal-Group-Id), so no `ratio`. No GPSI, no anyUe.
- **No per-application analytics.** The UPF measures per session (ADR-0661), so `appIds` are
  refused, and `anaOfAppList` is never filled. No AF input (steps 2a-b), no AMF input (steps 2g-h:
  TAC, CM state, location trends). No `sessInactTimer` (the N4 inactivity timer is not exposed).
- **Start and stop are known to the reporting period only** (10 s by default), and the first
  report of each session is a baseline. No UL/DL data rate is derived.
- **The `ts` average is a mean of absolute start times.** It is spec-literal ("Start time observed
  (average and variance)"). It is not a time-of-day average and builds no `recurringTime`.
- **Grouping per traffic characterization** is this implementation's reading of "List of
  communication time slots". Each group is one averaged slot.
- **The periodic threshold** (coefficient of variation 0.1, minimum 3 communications) is a
  configured heuristic. The spec gives no rule.
- **The SMF is a configured base URL** (`smf_base_url`), as for QOS_MON (ADR-0379), not NRF
  discovery (6.2.2.1).
- **Takeover:** a replica that dies leaves its SMF subscriptions behind, and they are not taken
  over. The same disclosure applies to QOS_MON.
- **No end-to-end volumes in CI.** The UPF has no datapath there (no CAP_NET_ADMIN), so it skips
  every report (ADR-0661). The integration test plays the UPF's part.
- **Area of Interest and Spatial granularity are not applied.**
- **Config.** `ue_communication` is not added to `config/nwdaf.json`. The defaults apply, so this
  PR stays in one area. A config PR can expose the keys.

**Verified** (2026-12-11, this branch):

- `NwdafUeCommunication.*`: 13 tests in `tests/integration/test_nwdaf_ue_communication.cpp`, all
  passed locally. The test binary was compiled from this branch and linked against the CI runner's
  Debug build of a67eb31e.
- The NWDAF binary compiles and links from this branch the same way. It did not run locally: it
  needs a Doris feature store, and the only one on this host belongs to CI.
- `NwdafUeCommunicationE2e.*` (3 tests) and `NwdafUeCommunicationSmf.ASubscriptionStartsAndIts
  DeletionStopsTheSmfCollection` (real NRF + SMF + NWDAF) compile; they run in CI first.
  The latter is the NWDAF → SMF leg ADR-0662 deferred to this PR.
- `NwdafPhaseA.AnUnsupportedAnalyticsIdIsA404NotAnEmpty200` now asks for DN_PERFORMANCE, which is
  still not computed.
- CI run 48751039492, build job, attempt 1 (2026-12-11): 1713 of 1715 passed.
  - `NwdafUeCommunicationSmf.*` reached the real SMF: the NWDAF logged its subscription
    `evtsub-1`. It failed only on the test's assumption of a relative Location; the SMF's is
    absolute. The test now accepts an absolute Location.
  - `NwdafOamCollect.CollectsFromTheRealSimulatorIntoTheOamPmTimeline` (ADR-0741, not changed by
    this ADR) read the delivery count 6 ms before the second delivery was counted. It now waits for
    the count as well. That is a test-only change.

**Rejected alternatives.**

- *Collect through the DCCF* (6.2.6.3.4). The DCCF does not serve an SMF UPF_EVENT source
  (SUBSCRIPTION_CANNOT_BE_SERVED). Adding that to the DCCF and MFAF is a larger change than this
  analytic needs. Rejected by the user's 2026-12-07 choice.
- *Subscribe at the UPF directly by UE IP* (TS 23.502 4.15.4.5.5). The NWDAF knows the SUPI, not
  the UE IP or the serving UPF; step 2c is via the SMF (same reason as ADR-0662).
- *Collect for every UE all the time (anyUE).* The SMF relays UPF_EVENT for one SUPI only
  (ADR-0662), and per-UE reports for all UEs would flood the timeline. Rejected by the user's
  choice: collection starts on subscribe.
- *One UeCommunication per detected communication, with zero variance.* That would report raw
  observations rather than the averaged statistics of Table 6.7.3.3-1, and the list would grow
  with the target period.
- *Count the first report's volume from the subscription's `startTime`.* That is wrong: the URR
  counts from the session's start, not the subscription's.

## Update 2026-12-12: compiler warnings in the collection test

The v0.3.2 CI build warned four times in `tests/integration/test_nwdaf_ue_communication_collection.cpp`:

- the volumes were `int` tuple elements passed as `std::uint64_t` (two `-Wsign-conversion` warnings);
- `url_encode` iterated a `std::string` as `unsigned char`, another `-Wsign-conversion` warning;
- the `TlsConfig` initializer left `verify` out (`-Wmissing-field-initializers`).

The volumes are now `std::uint64_t`, the character is cast explicitly, and `verify` is set to `{}` (no
extra check, as before). Test-only: no behaviour changes. Checked with a syntax-only compile with
`-Wconversion` (no warnings left in the file); CI runs the test.
