## ADR-0743: NWDAF USER_DATA_CONGESTION statistics from collected OAM cell throughput with a configured congestion level (TS 23.288 6.8)

**Date:** 2026-12-04. **Status:** Proposed.

**Context.** The second group C analytic on the `oam_pm` timeline (ADR-0741), after
QOS_SUSTAINABILITY (ADR-0742). The user chose it on 2026-12-04 ("move ahead fast, go with
USER_DATA_CONGESTION") for the v0.3.0 release. TS 23.288 is not in specs/; the shapes below are
from TS29520_Nnwdaf_EventsSubscription.yaml and TS29520_Nnwdaf_AnalyticsInfo.yaml (R19).

**The gap this ADR fills by configuration.** `UserDataCongestionInfo.congestionInfo.nsi` is a
`ThresholdLevel`, and its `congLevel` is a bare `integer` with no description, range or unit in
the YAML. How a level is derived from measurements is not defined in the stage-3 API. So the level
is **the operator's configured mapping** from TS 28.552 cell UE throughput to an integer, not a
3GPP formula (CLAUDE.md guardrail 8: configuration over code).

**Decision.** A new `nfs/nwdaf/src/user_data_congestion.hpp/.cpp`; it shares the cell mapping
(`oam_cells`) and the throughput reading with ADR-0742.

1. **Config** `user_data_congestion` {`direction` DL|UL, `levels[{level, below}]`}, `below` a
   TS 29.571 `BitRate`. A period's level is the highest `level` whose `below` exceeds the cell's
   `DRB.UEThpDl` (5.1.1.3.1) or `DRB.UEThpUl` (5.1.1.3.3); none is level 0. Invalid config is
   fatal at start. The lab: 1 below 70 Mbps, 2 below 45 Mbps, 3 below 20 Mbps.
2. **Served only with OAM collection configured** (and advertised in `nwdafInfo.eventIds` only
   then). Otherwise the existing `404` "not computed by this NWDAF".
3. **Nnwdaf_AnalyticsInfo:** `event-filter` `networkArea` (NCGI or TAI), `snssais` (the `.SNSSAI`
   subcounters), `userDataConReqs[0]` `orderCriterion` / `orderDirection`; `ana-req`
   `startTs`/`endTs` (clipped to the collection window) and `maxObjectNbr`.
4. **Nnwdaf_EventsSubscription:** `networkArea`, `snssaia`, `extraReportReq`, `userDataConOrderCri`
   and `congThresholds`: only entries at or above some threshold's `congLevel` are reported. A
   threshold without `congLevel` is `400 OPTIONAL_IE_INCORRECT` at
   `/eventSubscriptions/{i}/congThresholds`. No OAM data: `UNAVAILABLE_DATA`; nothing reached:
   no entry (as SLICE_LOAD_LEVEL with `loadLevelThreshold`).
5. **Output:** one `UserDataCongestionInfo` per cell, granularity period (and S-NSSAI):
   `networkArea.ncgis` = the cell, `congestionInfo.congType` = `USER_PLANE`, `timeIntev` = the
   period, `nsi.congLevel` = the level, `snssai` when per slice.
6. **Ordering:** by time window (default) or, for `NETWORK_STATUS_INDICATION`, by congestion level
   then time; ascending unless `DESCENDING`.

**Stubs, simplifications and non-conformance (disclosed):**

- **The congestion level is project-defined** (configured throughput bands, above). A consumer
  comparing levels across vendors would see a different scale. A low UE throughput is taken as
  user-plane congestion; it was not re-checked against TS 23.288 6.8 text.
- **SIMULATED input** (ADR-0740); the output has no field to say so.
- **User plane only.** `CONTROL_PLANE` and `USER_AND_CONTROL_PLANE` are never reported.
- **Statistics only:** no predictions, no `confidence`; `topAppListUl`/`topAppListDl` not built
  (no per-application data).
- **Ordering:** `CROSSED` is treated as ascending; the subscription's `userDataConOrderCri` has no
  direction, so it is ascending. Only the first `userDataConReqs` entry is used.
- `congThresholds` members other than `congLevel` are refused, not applied.
- `maxObjectNbr` counts entries, not cells.

**Verified (2026-12-04, this machine):** `nwdaf_user_data_congestion_tests` 5/5 on records the
simulator's generator builds from `config/oam-pm.json`, parsed by the ADR-0741 collector:
- the config rules and the highest-matching-level rule;
- every cell and period gets a level: cell 1 level 0 at 18:45 and 2 in the 19:00 evening
  scenario, cell 2 level 1 in both; the required YAML members present;
- `congThresholds`, ordering by level descending, `maxObjectNbr`, Area of Interest by NCGI;
- per-slice subcounters;
- a threshold without `congLevel` refused.
`nwdaf_qos_sustainability_tests` still 6/6 after the shared helpers moved; `nwdaf` builds. The
AnalyticsInfo route and the notifier were not run end to end (the binary needs Doris); the full
ctest suite was not run.

**Rejected alternatives.**

- **A fixed formula in code** (e.g. percent below a nominal rate). Rejected: the YAML defines no
  scale, a code formula would look standard when it is not, and changing it would need a rebuild.
- **PRB usage as the congestion indicator.** Not in the simulator's catalogue (ADR-0740); adding a
  TS 28.552 measurement needs its own spec lookup. Throughput was already collected.
- **Reporting only congested cells on AnalyticsInfo.** A level-0 entry is information ("not
  congested"); thresholds are a subscription feature.
