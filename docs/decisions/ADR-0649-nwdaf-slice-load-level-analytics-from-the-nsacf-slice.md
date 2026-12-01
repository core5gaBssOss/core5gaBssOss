## ADR-0649: NWDAF SLICE_LOAD_LEVEL analytics from the NSACF slice counts via the DCCF (TS 23.288 6.3)

**Date:** 2026-11-30. **Status:** Proposed.

**Context.** The NWDAF computes 3 of the 23 analytics IDs in the R19 `NwdafEvent` enum: NF_LOAD,
ABNORMAL_BEHAVIOUR and SERVICE_EXPERIENCE. On 2026-11-30 the user made NWDAF analytics the headline
of v0.3.0. Which analytics can be built depends on whether their input data reaches the NWDAF
today:

| Data source | Delivers notifications today |
|---|---|
| NRF NF status | Yes |
| SMF QOS_MON | Yes |
| NSACF slice reports | Yes; the DCCF already supports `nsacfDataSub` |
| AMF Namf_EventExposure | No: subscriptions are stored, nothing fires |
| UPF Nupf_EventExposure | No: same |
| Other SMF events | No: same |

TS 23.288 V19.7.0 Table 6.3.2A-2 lists the NSACF's "Current number of UEs registered in a NW slice"
and "Current number of PDU Sessions established in a NW slice" as inputs of slice load analytics.
So SLICE_LOAD_LEVEL is the one analytic buildable now. The user approved this procedure list on
2026-11-30:

1. Accept SLICE_LOAD_LEVEL in Nnwdaf_EventsSubscription and Nnwdaf_AnalyticsInfo, with an
   S-NSSAI filter and an optional `loadLevelThreshold`.
2. Collect the NSACF counts through the DCCF.
3. Compute a load level against configured quotas.
4. Output `sliceLoadLevelInfo` per the YAML, and notify on a threshold being reached.
5. Statistics only.

Specs, local copies: TS 23.288 V19.7.0 clause 6.3; TS 29.520 (REL-19 YAML)
`SliceLoadLevelInformation`, `EventSubscription.loadLevelThreshold` and `snssaia`,
`EventNotification.sliceLoadLevelInfo`, `AnalyticsData.sliceLoadLevelInfos`; TS 29.536
`SACEventSubscription`, `SACEvent`, `SACEventReport`; TS 29.575 `nsacfDataSub` and
`nsacfEventNotifs`.

**Decision:**

- **Collection.**
  - The NWDAF opens two DCCF collections: `nsacf_ues` (NUM_OF_REGD_UES) and `nsacf_pdu`
    (NUM_OF_ESTD_PDU_SESSIONS). Two are needed because a TS 29.536 SACEvent names one event type.
  - Each is PERIODIC (`notificationPeriod` = `data_collection.nsacf_report_period_seconds`), with
    `eventFilter` = the slices that have a quota. The DCCF fills in `eventNotifyUri` and `nfId`.
  - The MFAF delivers `nsacfEventNotifs`. Each SACEventReport is appended to one `nsacf`
    timeline in Valkey, the same CollectionStore the NRF data uses.
  - The collector loop (one holder replica, heartbeat, take-over, release on shutdown) is now one
    function run per collection: NRF, `nsacf_ues` and `nsacf_pdu`. It is not copied per source.
- **Analytic (`nwdaf::slice_load_level`, pure).** TS 29.520 defines `LoadLevelInformation` only as
  an integer, so its derivation is ours to define:
  - after each report in the window, a slice's load is max(UEs / max UEs, PDU sessions / max PDU
    sessions) × 100, from the latest counts seen so far;
  - the output is the mean of those values over the window, rounded and capped at 100.

  The maxima are the slice's admission quotas, configured in `data_collection.slice_quotas` in the
  NSACF config's own shape. No NSACF API carries them. A slice with no quota or no report is
  omitted, never reported as zero.
- **Exposure.**
  - Nnwdaf_AnalyticsInfo answers `sliceLoadLevelInfos`, filtered by `eventFilter.snssais`.
  - The periodic Nnwdaf_EventsSubscription notifier sends one EventNotification per slice,
    because `sliceLoadLevelInfo` holds a single entry. It honours `snssaia`, the spec's own
    spelling.
  - With `loadLevelThreshold`, only slices at or above it are notified. If none is, nothing is
    sent: `eventNotifications` has `minItems: 1`.
  - Without a threshold, a tick with no slice data says `UNAVAILABLE_DATA`.
  - The NWDAF profile's `eventIds` lists SLICE_LOAD_LEVEL.
- **Config.** `data_collection.slice_quotas` and `data_collection.nsacf_report_period_seconds`
  are both optional: without quotas, no NSACF collection is opened and SLICE_LOAD_LEVEL answers
  404 as before. With quotas, the period is required. This PR ships the code with the feature off
  in every shipped config, because CONTRIBUTING.md allows one area per PR. Two follow-up PRs turn
  it on: the GUI config schema (`area/gui`, which rejects unknown keys), then `config/nwdaf.json`,
  the compose lab and the Helm chart with the NSACF's own two lab slices (`area/automation-deploy`).

**Verification.**

- `tests/conformance/test_nwdaf_slice_load.cpp`, 6 tests (`NwdafSliceLoad.*`), cover:
  - the mean-of-percentages definition, and the busier of UEs and PDU sessions setting the load;
  - the cap at 100;
  - omission without a quota or without reports;
  - S-NSSAI keying by SD, case-insensitive, and the filter;
  - `additionReports`, and skipping malformed items.
- All 6 pass in a standalone ASan/UBSan build of `analytics.cpp` with the test.
- `nfs/nwdaf/src/main.cpp` and `analytics.cpp` pass a syntax-only compile with the build's flags.
- Not run here: the NWDAF binary, the DCCF→NSACF→MFAF delivery path end to end, and any
  integration test. That waits for CI.

**Rejected alternatives.**

- *Subscribe to the NSACF directly from the NWDAF* (as for the SMF QOS_MON feed). The DCCF already
  brokers NSACF data. TS 23.288 6.2.6.3.4 data collection goes through the DCCF, and a direct
  subscription would duplicate the NSACF's subscriber.
- *Take the quotas from the NSACF.* No TS 29.536 operation exposes the admission maximum.
  `percValueNumUes` exists only as a threshold the subscriber sets, not as a reported value.
- *Report the latest count instead of a window mean.* The analytic is "statistics over the
  Analytics target period" (6.3.1). A single sample would make the output depend on report timing.
- *AMF/SMF registration events as the input.* They are not delivered today (see Context). Making
  the AMF send its events is the next NWDAF-enabling PR.

**Disclosed.**

- Statistics only: no prediction and no `confidence` (Tables 6.3.3A-3/-4). There is no NSI-level
  output (`NsiLoadLevelInfo`, NSI_LOAD_LEVEL), because the project does not use NSI IDs.
- No `listOfAnaSubsets`, no Area of Interest, and no `numOfUes`/`numOfPduSess` averages and
  variances (Table 6.3.3A-2): `SliceLoadLevelInformation` has no field for them. They exist only
  in `NsiLoadLevelInfo`.
- No OAM input (Table 6.3.2A-1, TS 28.552 counters), and no NF-load component in the slice load.
- The load-level formula is implementation-defined, as recorded above.
- Notifications follow the existing periodic notifier (`notify_interval_seconds`), not
  `repPeriod` per subscription. That is the same behaviour as the other analytics.
- The quotas are configured twice, in the NSACF and in the NWDAF, and must be kept equal by the
  operator.

Update 2026-12-01 (part 3, after #104 merged): `config/nwdaf.json`, the compose lab configs
(regenerated by `tools/lab/gen_compose_config.py`) and the Helm chart now set `slice_quotas` for the
NSACF's two lab slices (sst 1/sd 000001: 100 UEs, 200 PDU sessions; sst 2: 10 and 20) and
`nsacf_report_period_seconds: 60`. The GUI schema is regenerated from the config by
`gui/schema-gen/derive_nf_config_schemas.py` (ADR-0425); it is derived, not hand-written, so the
"two follow-up PRs" in the Config paragraph above became this one. The quotas must still be kept
equal to `config/nsacf.json` by hand (disclosed above).
