## ADR-0742: NWDAF QOS_SUSTAINABILITY statistics from collected OAM RAN UE throughput (TS 23.288 6.9)

**Date:** 2026-12-04. **Status:** Proposed.

**Context.** ADR-0741 puts OAM measurements into the NWDAF's `oam_pm` timeline. QOS_SUSTAINABILITY
(TS 23.288 6.9) is the first group C analytic to read them. The user asked on 2026-12-04 to move
fast for the v0.3.0 release; this is the smallest conformant slice of 6.9 the collected data
supports. TS 23.288 itself is not in specs/: the stage-2 input tables were cited in ADR-0740 and
were not re-read for this ADR. The shapes below are from TS29520_Nnwdaf_EventsSubscription.yaml
(R19).

**Decision.** A new `nfs/nwdaf/src/qos_sustainability.hpp/.cpp`; `main.cpp` wires it in.

1. **Served on Nnwdaf_EventsSubscription only.** The thresholds (`ranUeThrouThds`,
   `qosFlowRetThds`, `e2eDelayThds`) exist only in `EventSubscription`; the AnalyticsInfo
   `EventFilter` has `qosRequ` but no threshold. An AnalyticsInfo request for QOS_SUSTAINABILITY
   gets the existing `404` with a detail saying so.
2. **RAN UE throughput only.** A subscription without `ranUeThrouThds`, or with a value that is
   not a TS 29.571 `BitRate`, is `400` `OPTIONAL_IE_INCORRECT` pointing at
   `/eventSubscriptions/{i}/ranUeThrouThds`.
3. **Input.** The `oam_pm` records of TS 28.552 `DRB.UEThpDl` (5.1.1.3.1), or `DRB.UEThpUl`
   (5.1.1.3.3) when config `qos_sustainability_direction` is `UL` (default `DL`), in kbit/s.
   - With `snssaia`: the `.SNSSAI` subcounters of those slices.
   - Else with `qosRequ.5qi`: the `.QOS` subcounter of that 5QI.
   - Else the cell total.
4. **Cells.** Config `oam_cells[]` maps each measured `NRCellDU` DN to its `Ncgi` and `Tai`
   (TS 29.571 types). The lab has the UERANSIM gNB's cell (PLMN 999/70, NCI `000000010`, TAC
   `000001`) and the simulator's second cell (NCI `000000020`, which exists only in the
   simulator). `networkArea` filters by `ncgis` or `tais`.
5. **Output.** One `QosSustainabilityInfo` per (granularity period, threshold, S-NSSAI), with
   `areaInfo.ncgis` = the cells whose throughput was **below** the threshold in that period,
   `startTs`/`endTs` = the period, `ranUeThrouThd` = that threshold, `snssai` when per slice.
   The period is the subscription's `extraReportReq` `startTs`/`endTs` clipped to the collection
   window, and `maxObjectNbr` caps the entries.
6. **Notification.** No OAM record in the window: `failNotifyCode` `UNAVAILABLE_DATA`. Records but
   no threshold crossed: no entry, and no notification if nothing else is due (as
   SLICE_LOAD_LEVEL with `loadLevelThreshold`).
7. **NF profile.** `QOS_SUSTAINABILITY` is added to `nwdafInfo.eventIds` only when OAM collection
   is configured.

**Stubs, simplifications and non-conformance (disclosed):**

- **SIMULATED input.** The throughput comes from the simulated OAM source (ADR-0740); the
  analytics output does not carry that flag (no YAML field for it). Every record in `oam_pm` does.
- **Statistics only.** No predictions: `confidence` is never set, and a period in the future is
  clipped to now.
- **Not computed:** `qosFlowRetThds` (needs TS 28.554 retainability, not in the simulator) and
  `e2eDelayThds`.
- **"Below the threshold" is this project's reading** of a RAN UE throughput threshold crossing
  for sustainability (a drop in throughput). It was not re-checked against TS 23.288 6.9 text.
- **One direction per NWDAF** (config), because `ranUeThrouThds` carries no direction.
- **`qosRequ` other than `5qi`** (GFBR, PDB, PER, resource type, device speed/type) is ignored.
- **`fineAreaInfos`**, **NetworkSliceInfo** mapping and per-UE/MDT inputs are not used.
- **Cell-to-NCGI mapping is configured**, not read from the OAM (TS 28.541 NRCellDU attributes).
- **No OAM collection configured** (no `oam_pm_base_url`): the event is not advertised, but a
  subscription is still accepted and answered `UNAVAILABLE_DATA`.

**Verified (2026-12-04, this machine):** `nwdaf_qos_sustainability_tests` 6/6, on records built
by the simulator's own generator from `config/oam-pm.json` and parsed by the ADR-0741 collector:
- `BitRate` conversion, and the request rule (`ranUeThrouThds` only);
- the lab's evening scenario: only cell 1 in the 19:00 period below 40 Mbps;
- a higher threshold catching both cells in every period;
- slice and 5QI subcounters;
- the Area of Interest by NCGI and by TAI, the period and `maxObjectNbr`.
The `nwdaf` binary builds. The subscription route and notifier were not exercised end to end (the
binary needs Doris), and the full ctest suite was not run.

**Rejected alternatives.**

- **Computing it on AnalyticsInfo from `qosRequ` alone.** There is no threshold to compare with,
  so any answer would be invented.
- **Reporting every cell with its measured value.** `QosSustainabilityInfo` has no value field;
  its shape is "these locations crossed this threshold".
- **Reading cell identities from the DN string.** The DN is project-chosen; a config mapping is
  explicit and swappable.
