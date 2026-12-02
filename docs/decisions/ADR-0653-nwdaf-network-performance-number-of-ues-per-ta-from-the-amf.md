## ADR-0653: NWDAF NETWORK_PERFORMANCE number of UEs per TA from the AMF location reports

**Date:** 2026-12-02. **Status:** Proposed.

**Context.** NWDAF analytics coverage is the v0.3.0 headline (ADR-0572). ADR-0652 (UE_MOBILITY)
makes the NWDAF collect the AMF's LOCATION_REPORTs through the DCCF for every UE. Network
performance analytics (TS 23.288 V19.7.0 6.6) can use the same data:
- Table 6.6.2-2 lists "Number of UEs -- AMF -- Number of UEs in an Area of Interest".
- 6.6.2 says "The NWDAF shall be able to collect UE mobility information as stated in clause
  6.7.2.2".

The user approved this procedure list on 2026-12-02: TS 23.288 6.6, statistics only. The Table
6.6.2-2 input is the AMF's number of UEs in an Area of Interest, counted from the AMF location
reports ADR-0652 collects. The output is TS 29.520 `nwPerfs` with `nwPerfType` NUM_OF_UE per TA.
gNB status and resource usage need OAM data and are not built. The PR is stacked on ADR-0652's.

**Decision:**

- **Analytic** (`nwdaf::num_of_ue_per_ta`, `nfs/nwdaf/src/analytics.{hpp,cpp}`). Table 6.6.3-1
  defines "Number of UEs" as "Average number of UEs observed in the area subset". It is computed
  as a time-weighted average:
  - Sum, over UEs, the time each one spent in the TA inside the period, then divide by the period
    and round to the nearest integer.
  - A UE's stays are the ones UE_MOBILITY uses (`nr_location_stays`, now shared by both analytics).
    A stay lasts until the UE's next report of another location, or until the period end.
  - The TAI match ignores the TAC's case.
- **Output.** One TS 29.520 `NetworkPerfInfo` per TAI of the Area of Interest, in the order given.
  - Fields: `networkArea` {tais: [that TAI]}, `nwPerfType` NUM_OF_UE, `anaPeriod` (the period) and
    `absoluteNum`. These satisfy the YAML's required `networkArea`, `nwPerfType`, and one of
    `relativeRatio`/`absoluteNum`.
  - A TA where no UE was seen reports 0. With no location report collected at all, nothing is
    reported.
  - `maxObjectNbr` keeps the first that many TAs.
- **Request.**
  - The Area of Interest (`networkArea.tais`) is required; TS 23.288 6.6.1 makes it mandatory for
    "any UE".
  - The target is any UE (`anyUe`, or no target), or a list of SUPIs that restricts the count.
  - GPSIs, internal group ids, or an area without TAIs are answered 400 with `invalidParams`.
    Nnwdaf_AnalyticsInfo uses `OPTIONAL_QUERY_PARAM_INCORRECT`, naming `query event-filter` or
    `query tgt-ue`. Subscribe and Update use `OPTIONAL_IE_INCORRECT`, naming
    `/eventSubscriptions/{i}/networkArea` or `/tgtUe`.
- **Types.** A request whose `nwPerfTypes` (or a subscription's `nwPerfRequs`) lists no NUM_OF_UE
  gets no entries. A subscription then gets `failNotifyCode` UNAVAILABLE_DATA.
- **Period.** The target period works as in ADR-0652. It is `startTs`/`endTs`, clipped to the
  observation window and to now. The code is factored into `target_period` in `main.cpp`.
- **NRF profile.** NETWORK_PERFORMANCE is added to `nwdafInfo.eventIds`.

**Verification.**

- `tests/conformance/test_nwdaf_network_performance.cpp` has six `NwdafNetworkPerformance.*`
  tests. They cover:
  - the time-weighted average and its rounding;
  - TAC case and a TA with no UE;
  - a SUPI target;
  - a UE that arrived before the period;
  - `maxObjectNbr`;
  - no report or an empty period.

  They passed locally together with the six ADR-0652 tests after the shared-stay refactor: 12 of 12
  in a standalone binary, not the full `conformance_tests` target.
- `tests/integration/test_nwdaf_ue_mobility_collection.cpp` gains two cases:
  - `NumberOfUesPerTaFromTheSameCollection`: two UEs in a TA unique to the run, delivered as the
    MFAF would, average one UE;
  - `NetworkPerformanceWithoutAnAreaIsRejectedNamingTheFilter`.

  They were syntax-checked locally and run in CI.

**Disclosed, not implemented.**

- **Other network performance types** are not computed, because they need OAM or other inputs
  this project does not collect (Table 6.6.2-1): GNB_ACTIVE_RATIO, the gNB computing, memory, disk
  and resource usages, SESS_SUCC_RATIO and HO_SUCC_RATIO. Communication and mobility performance
  are not built either.
- **Predictions** (Table 6.6.3-2) and `confidence` are not built.
- **`relativeRatio`** is not set; it is a ratio against a whole the AMF data does not give.
- **Request options not applied:**
  - an Area of Interest given as cells, E-UTRA cells or RAN nodes;
  - spatial and temporal granularity sizes;
  - the preferred ordering of results;
  - traffic type of interest;
  - accuracy;
  - the `nwPerfRequs` reporting thresholds (only their types are used).
- **Inherited from ADR-0652:**
  - only NR locations;
  - deregistration does not end a stay;
  - the AMF collection is for every UE, and the Nudm_SDM user-consent check is not built.

**Rejected alternatives.**

- *The number of distinct UEs seen in the TA during the period.* Table 6.6.3-1 asks for the
  average number observed. A distinct count would rise with every UE that passes through briefly.
- *A separate AMF collection with a `presenceInfoList` area filter.* The AMF ignores event filters
  (ADR-0651), and one anyUE collection already carries every UE's location.
