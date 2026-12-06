## ADR-0741: NWDAF data collection from OAM: TS 28.550 measurement jobs and TS 28.532 file data reporting into the oam_pm timeline

**Date:** 2026-12-04. **Status:** Proposed.

**Context.** The NWDAF group C analytics (TS 23.288 6.8, 6.9, 6.18, 6.22 and 6.23) need OAM
measurements. ADR-0740 added a SIMULATED OAM producer (`simulators/oam-pm`). This ADR adds the
NWDAF's side of TS 23.288 6.2.3.2 "Procedure for data collection from OAM". The user approved the
procedure list on 2026-12-04, including no failover in this PR.

**Why directly at the OAM, not through the DCCF.** In the R19 YAML, the DCCF and ADRF
`DataSubscription` (TS29575_Nadrf_DataManagement.yaml, used by TS29574_Ndccf_DataManagement.yaml)
names its sources as `amfDataSub`, `smfDataSub`, `udmDataSub`, `afDataSub`, `nefDataSub`,
`nrfDataSub`, `nsacfDataSub`, `upfDataSub`, `gmlcDataSub`, `lmfDataSub` and `pcfDataSub`. None of
them is an OAM source, so routing OAM data through the DCCF has no stage-3 basis.

**Decision:** a new `nfs/nwdaf/src/oam_collect.hpp/.cpp` (`OamCollector`). `main.cpp` only wires
it in: one inbound route and one setup thread.

1. **Turned on by config.** `oam_pm_base_url` (env `NWDAF_OAM_PM_BASE_URL`) and `oam_pm`
   {`mns_root`, `mns_version`, `jobs[]`}. Each job is a TS28550 `measJobCreation-RequestType`
   body, with `reportingMethod` forced to `file`. With no base URL there is no OAM collection.
   The lab config has two jobs:
   - `NRCellDU`: `DRB.UEThpDl/Ul`, `DRB.AirIfDelayDl/Ul`;
   - `EP_N3`: the four GTP delays.
   Both use 900 s periods.
2. **Subscribe** (`POST …/fileDataReportingMnS/{v}/subscriptions`, TS 28.532 YAML).
   `consumerReference` is `{self_base_url}/nwdaf-inbound/v1/oam-file-ready`. The subscription
   comes first, so no file of a job is missed.
3. **Create the jobs** (`POST …/PerfMeasJobCtrlMnS/{v}/measJobs`).
   - Each `unsupportedList` entry of a `202` is logged.
   - A `4xx` other than `429` is a configuration the OAM refuses: it is logged as an error and
     not retried.
   - Anything else is retried every 10 s.
   - Steps 2–3 run in one NWDAF replica, the one that takes the `open_collection` lock on
     `nwdaf:coll:oam_pm`.
4. **Notification** (6.2.3.2 step 4).
   - `notifyFileReady` and `notifyFilePreparationError` are read through the generated
     `sa5_gen` types and answered `204`.
   - The route is mTLS without OAuth2 (TS 33.501 13.4.1.0).
   - A malformed body gets a `400` with the YAML's TS 28.623 `ErrorResponse`, not ProblemDetails.
   - A preparation error is counted and nothing is stored, so the analytics see a gap.
5. **File transfer** (TS 28.532 11.6.2, HTTPS, mTLS). A file is fetched only when all three hold:
   - `fileLocation` starts with the configured `oam_pm_base_url` + `/`. A URL is never fetched
     just because a notification named it.
   - `fileDataType` is `Performance`.
   - `fileFormat` is `x-5gc-r19-simulated-pm-json/1`.

   A Valkey key `nwdaf:oam:file:<fileLocation>` (SET NX, 24 h) drops a repeated notification of
   the same file. It is deleted again if the fetch fails, so a later notification can retry.
6. **Store** one record per (measured object, measurement, granularity period) in
   `collection_store` source `oam_pm` (`nwdaf:collected:oam_pm`, the existing window and cap).
   Each record is the file's measurement entry as given (`name`, `unit`, `ts28552Clause`, `value`
   and the subcounter lists), plus `measObjDn`, `iOCName`, `jobId`, `beginTime`, `endTime` and
   the file's `simulated` flag.
7. **Metrics.** `nwdaf_oam_files_total{outcome}`, where outcome is one of `collected`,
   `preparation_error`, `refused`, `fetch_failed` or `duplicate`.

**Stubs, simplifications and non-conformance (disclosed):**

- **Simulator format only.** The only file format understood is the SIMULATED producer's
  project-defined JSON (ADR-0740), so a real OAM's TS 28.550 file is refused at step 5. Every
  record carries `simulated: true`, so each analytic built on it can say its input was simulated.
- **No failover, no clean-up.** If the replica holding the subscription and jobs dies, no other
  replica takes over. Nothing is unsubscribed or deleted at shutdown.
- **Simulator restart.** If the simulator restarts, it loses its jobs and subscriptions (they are
  in memory), but the NWDAF's lock key stays, so the NWDAF does not recreate them until
  `nwdaf:coll:oam_pm` is deleted. This is the same as QOS_MON (ADR-0379).
- **Arrival-time ordering.** Records are ordered by arrival time (the store's score), not by
  measurement period. Analytics read `beginTime` and `endTime` from the record.
- **Inline fetch.** The file is fetched inside the notification handler, under the shared client
  mutex. That's fine for the lab's small files, but a slow OAM would hold a server thread.
- **No slice mapping.** NetworkSliceInfo (TS 28.541) is not used to map slices to cells. The
  file's S-NSSAI subcounters are used as they are.
- **Helm.** The generated Helm configs of `nwdaf` and `nwdaf-mtlf` now name `https://oam-pm:7840`,
  but the simulator has no Helm chart yet (ADR-0740). In Kubernetes the setup thread keeps retrying
  and logging until one exists, and nothing else is affected.
- **MTLF.** The MTLF runs the same binary and config, so it may be the replica that takes the lock.
  Its records land in the same shared Valkey timeline.
- **Not served yet.** No analytic reads the `oam_pm` timeline yet. The group C analytics are the
  next PRs.

**Verified (2026-12-04, this machine):** `nwdaf_oam_collect_tests`. The tests cover:
- the config from `config/nwdaf.json`, and that collection is off without a base URL;
- the refusal rules (foreign host, prefix trick, format, data type);
- a simulator-built PM file turned into records;
- against the real `oam-pm` binary and Valkey, with one-second periods: setup; records of both
  object classes in the `oam_pm` timeline, all `simulated`; a duplicate notification not stored
  again; a malformed notification answered with the `ErrorResponse` body.

The NWDAF binary was compiled but not run end to end (it needs Doris), and the full ctest suite
was not run.

**Rejected alternatives.**

- **Collecting through the DCCF.** The R19 `DataSubscription` has no OAM source (above).
- **Fetching on a worker thread.** This would answer the notification sooner, but adds an
  unbounded queue or thread to bound. Deferred until a real OAM's file sizes need it.
- **Takeover with a heartbeat, as the DCCF collection does.** The user chose no failover for this
  PR.
- **Storing the file whole.** Analytics would have to re-parse files. One record per period keeps
  the window and cap trimming meaningful.
