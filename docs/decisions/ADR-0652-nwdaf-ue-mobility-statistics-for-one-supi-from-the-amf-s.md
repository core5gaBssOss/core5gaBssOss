## ADR-0652: NWDAF UE_MOBILITY statistics for one SUPI from the AMF's location reports collected through the DCCF

**Date:** 2026-12-02. **Status:** Proposed.

**Context.** NWDAF analytics coverage is the v0.3.0 headline (ADR-0572). The NWDAF serves 4 of the
23 R19 analytics IDs. UE_MOBILITY (TS 23.288 V19.7.0 6.7.2) needs the AMF's input from Table
6.7.2.2-1: the SUPI, and the TA or cells the UE enters, each with a timestamp. ADR-0651 made the
AMF send Namf_EventExposure LOCATION_REPORT notifications. The rest of the path already exists:
- The DCCF accepts `amfDataSub` and subscribes at the AMF (`nfs/dccf/src/main.cpp`, `aim_amf`).
- The MFAF puts an AMF notification into TS 29.575 `NotificationData.amfEventNotifs`
  (`nfs/mfaf/src/classify.cpp`).

The user approved this procedure list on 2026-12-02:
- **Input** (Table 6.7.2.2-1, AMF rows only): the SUPI and the TA/cell the UE enters, with a
  timestamp. It is collected through the existing DCCF path (ADR-0368). The DCCF subscribes to
  Namf_EventExposure LOCATION_REPORT.
- **Output** (Table 6.7.2.3-1, statistics only): time slots over the target period, each with the
  UE's location (TAI + NCGI). The body is TS 29.520 `ueMobs`, served by Nnwdaf_AnalyticsInfo and
  by Nnwdaf_EventsSubscription notifications (6.7.2.4).
- **Target:** one SUPI. A group target is answered 400.
- **Not built:** everything else in 6.7.2, disclosed below.

**Decision:**

- **Collection.** With `data_collection.via_dccf`, the NWDAF opens one more DCCF collection,
  `amf`. It is an `amfDataSub` (TS 29.518 AmfEventSubscription):
  - `eventList` [{type: LOCATION_REPORT}], `anyUE: true`, `options.trigger` CONTINUOUS.
  - The DCCF fills in `eventNotifyUri`, `notifyCorrelationId` and `nfId`.
  - The collection follows the same rules as the NRF and NSACF collections: one holder replica,
    and the Valkey timeline `nwdaf:collected:amf`, trimmed to the observation window.
  - The inbound route `/nwdaf-inbound/v1/notifications/amf` appends each
    `dataAnaNotif.dataNotif.amfEventNotifs` entry to that timeline.
  - There is no config switch. The collection is opened whenever the DCCF collection is on, as the
    NRF one is, and every lab and Helm config already names the DCCF and the AMF. So the PR stays
    in one area.
- **Analytic** (`nwdaf::ue_mobility`, `nfs/nwdaf/src/analytics.{hpp,cpp}`). It reads the
  LOCATION_REPORTs for the SUPI that carry an `nrLocation` and a timestamp.
  - **Stays:** one time slot per stay. Consecutive reports of the same TAI + NCGI are one stay,
    which lasts until the next report of a different location.
  - **Last stay:** it lasts until the period end. That is the UE's last known location, Table
    6.7.2.2-1 NOTE 1.
  - **Clipping:** each slot is clipped to the period, and a stay that began earlier counts from the
    period start.
  - **Slot fields:** `ts` (the clipped start), `duration` (whole seconds) and `locInfos`
    [{loc: {nrLocation: {tai, ncgi}}}]. The YAML requires `duration`, `locInfos`, and `ts` or
    `recurringTime`. The generated DTO has them all optional, so the code sets all three.
  - **Order and limit:** slots are in ascending time order. `maxObjectNbr` keeps the latest that
    many.
  - **`ratio` is not set.** Table 6.7.2.3-1 defines it as "Percentage of UEs in the group (in the
    case of a UE group)". The procedure list said each slot would carry a ratio; for one UE there
    is no group, so it is left out.
- **Period.** The analytics target period is the request's `startTs`/`endTs`, clipped to the
  observation window (no data exists before it) and to now. A future period asks for predictions,
  which are not built.
- **Target check.** The target must be exactly one SUPI. TS 29.520 UeMobility carries no SUPI, so a
  result for several UEs could not say whose slots are whose. Anything else is answered 400:
  - Nnwdaf_AnalyticsInfo answers `OPTIONAL_QUERY_PARAM_INCORRECT`, `invalidParams` "query tgt-ue".
  - Subscribe and Update answer `OPTIONAL_IE_INCORRECT`, `invalidParams`
    "/eventSubscriptions/{i}/tgtUe".
- **Notifications.** The subscription notifier puts `ueMobs` into the EventNotification. With no
  report for the UE in the period it sends `failNotifyCode` UNAVAILABLE_DATA, as SLICE_LOAD_LEVEL
  does.
- **NRF profile.** UE_MOBILITY is added to the NRF profile's `nwdafInfo.eventIds`.

**Verification.**

- `tests/conformance/test_nwdaf_ue_mobility.cpp` has six `NwdafUeMobility.*` tests of the analytic.
  They cover:
  - one slot per stay in time order, with the YAML-required members;
  - repeated reports of one cell forming one stay;
  - clipping to the period start and end;
  - other UEs, other report types and unusable reports being ignored;
  - `maxObjectNbr`;
  - no report.

  All six passed locally. They ran in a standalone binary (`analytics.cpp` plus the test, linked
  against this machine's built `sbi_core` and `sbi_generated`), not the full `conformance_tests`
  target.
- `tests/integration/test_nwdaf_ue_mobility_collection.cpp` runs a real NRF and NWDAF. It delivers
  two AmfEventNotifications to `/nwdaf-inbound/v1/notifications/amf`, as the MFAF would, and
  checks three things:
  - the UE_MOBILITY GET returns the two slots;
  - a GET without a SUPI target is answered 400 naming `query tgt-ue`;
  - a group subscription is answered 400 naming `/eventSubscriptions/0/tgtUe`.

  It was syntax-checked locally and runs in CI. It was not run locally, because this machine is a
  CI runner.

**Disclosed, not implemented.**

- **Predictions** (Table 6.7.2.3-2), confidence and `durationVariance` are not built.
- **Other inputs** are not used:
  - OAM MDT data;
  - LCS fine-granularity location;
  - AF service data (Table 6.7.2.2-2);
  - the AMF's TAC, frequent mobility registration update, UE access behaviour trends and UE
    location trends.
- **Other targets** are not served: groups (`intGroupIds`), `anyUe`, GPSIs. With them, `ratio`,
  the UE geographical distribution and UE direction (`directionInfos`) are not built either.
- **Analytics Filter Information** is not applied: AOI, visited AOI(s), linear distance threshold,
  spatial/temporal granularity, preferred granularity and orientation. Neither are the UE Location
  order indicator, accuracy and `accPerSubset`.
- **Location kinds.** Only an NR location is used; the AMF reports nothing else (ADR-0651).
- **Deregistration** does not end a stay. The collection asks for LOCATION_REPORT only, so a UE
  that deregistered keeps its last location until the period end.
- **User consent.** The AMF collection covers every UE (`anyUE`). The Nudm_SDM user-consent check
  (TS 23.288 6.7.1) is not built, as for the NWDAF's other collections (ADR-0368).
- **Pass-through config.** The NWDAF does not pass `immediateFlag` or event filters to the AMF.

**Rejected alternatives.**

- *Fixed time slots with a ratio of time per location.* For one UE that reports a dwell-time share
  under `ratio`, which TS 23.288 defines as a share of the UEs in a group. One slot per stay uses
  only what the table defines.
- *Subscribe to the AMF directly, without the DCCF.* The NWDAF's other collections go through the
  DCCF (ADR-0368), which also keeps one AMF subscription for all consumers. A second path would
  duplicate the collection holder logic.
- *A config switch that ships the collection off (as ADR-0649 did for the NSACF).* The NSACF
  collection needs per-slice quotas, which have no sensible default. The AMF collection needs
  nothing beyond the DCCF and AMF URLs every config already has.
