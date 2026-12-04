## ADR-0740: Simulated OAM performance-data source for NWDAF group C: TS 28.550 measurement jobs and TS 28.532 file data reporting, project-defined JSON file

**Date:** 2026-12-04. **Status:** Proposed.

**Context.** The NWDAF group C analytics (QOS_SUSTAINABILITY TS 23.288 6.9,
USER_DATA_CONGESTION 6.8, E2E_DATA_VOL_TRANS_TIME 6.18, SIGNALLING_STORM 6.22,
QOS_POLICY_ASSIST 6.23) take OAM measurements as input: NG-RAN UE throughput and air-interface
delay, and GTP delays between the PSA UPF and NG-RAN or the UE (TS 23.288 tables 6.8.2-1,
6.9.2-1/-3, 6.18.2-1, 6.23.2-2). Nothing in the lab produces them. UERANSIM has no OAM interface,
and the UPF exports only byte and packet counters to Prometheus (ADR-0654), not SA5 files. The
user decided on 2026-12-03 that group C is fed by a simulated radio/OAM source, disclosed as
simulated everywhere, and approved this procedure list for it the same day.

TS 23.288 6.2.3.2 "Procedure for data collection from OAM" is an abstraction of TS 28.532 file
data reporting: the NWDAF subscribes, the OAM processes data, sends notifyFileReady
(TS 28.532 11.6.1.1), and the NWDAF fetches the file (11.6.2). The R19 YAML in specs/ covers the
job control (TS28550_PerfMeasJobCtrlMnS.yaml), the subscription, notifications and file listing
(TS28532_FileDataReportingMnS.yaml), and their common types (TS28623_ComDefs.yaml). It does
**not** cover the content of the PM data file. That format is TS 28.550's, and TS 28.550 is not in
specs/.

**Decision:**

- **A new simulator, `simulators/oam-pm/`**: library `oam_pm_core`, binary `oam-pm`. It
  implements from the R19 YAML:
  - `POST/GET {MnSRoot}/PerfMeasJobCtrlMnS/{MnSVersion}/measJobs`
  - `GET/DELETE .../measJobs/{jobId}`
  - `POST {MnSRoot}/fileDataReportingMnS/{MnSVersion}/subscriptions`
  - `DELETE .../subscriptions/{subscriptionId}`
  - `GET .../files`
  - the `notifyFileReady` and `notifyFilePreparationError` callbacks to the subscriber's
    `consumerReference`
  - the file download over HTTPS (TS 28.532 11.6.2: the producer is the server)
- **Generated types.** The request, response and notification types are generated from those
  three YAML files by tools/sbi-codegen into the new library `libs/sa5-generated` (namespace
  `sa5_gen`). The library is kept apart from `sbi_gen` so that no SBI type is renamed by
  name disambiguation.
  - The generator now maps characters that are not legal in a C++ identifier in a *schema* name
    to `_`, as it already did for field names. The SA5 YAMLs use names like
    `measJobCreation-RequestType`.
  - The generated output for all 164 3GPP pilot files (3,516 types) and for the TM Forum files
    was diffed before and after this change, and is byte-identical.
- **The measurement catalogue.** Every entry is quoted from TS 28.552 V19.8.0 (specs/TS_28_552.pdf),
  items d) to f):

  | Measurement | TS 28.552 | Object class | Unit | Forms produced |
  |---|---|---|---|---|
  | DRB.AirIfDelayDl / Ul | 5.1.1.1.1 / 5.1.1.1.3 | NRCellDU | 0.1 ms | total; `_Filter` per (5QI, S-NSSAI) |
  | DRB.UEThpDl / Ul | 5.1.1.3.1 / 5.1.1.3.3 | NRCellDU | kbit/s | total; `.QOS`; `.SNSSAI` |
  | GTP.DelayUlPsaUpfNgranMean / Dl | 5.4.7.1.1 / 5.4.7.2.1 | EP_N3, EP_N9 | µs | `.5QI`; `.SNSSAI` |
  | GTP.DelayDlPsaUpfUeMean / Ul | 5.4.9.1.1 / 5.4.9.2.1 | EP_N3, EP_N9 | 0.1 ms | `.SNSSAI` |

  A measurement the catalogue lacks, one not measured on the job's `iOCName`, or one with no
  configured baseline goes back in `unsupportedList` with a reason (`202`). It is never
  produced. If nothing is supported, the reply is `400`.
- **The file is project-defined JSON (user decision 2026-12-03, option b), not TS 28.550.**
  - `FileInfo.fileFormat` is `x-5gc-r19-simulated-pm-json/1` and the body carries
    `"simulated": true`.
  - The body holds one entry per granularity period, each with its `measObjDn`, the
    measurements, `unit`, `ts28552Clause`, and the subcounter lists `perFiveQi`, `perSnssai`
    and `perFiveQiAndSnssai`. Those list names are project-chosen keys, not 3GPP fields.
  - A real OAM consumer cannot read it. When TS 28.550 is vendored into specs/, the format is
    replaced by the standard one.
- **Configuration over code** (`config/oam-pm.json`):
  - measured objects, their 5QIs, S-NSSAIs and scale;
  - a baseline and a noise fraction per measurement;
  - a 24-hour profile;
  - timed scenarios that multiply named measurements on matching objects, or make a period's
    file fail (`notifyFilePreparationError`).
  - Values are deterministic for a given seed, object, measurement, subcounter and period.
- The job and subscription stores are bounded (`max_jobs`, `max_subscriptions`; `429` when full).
  Files expire after `file_retention_seconds`.
- **"Simulated" stays visible:**
  - every notification's `additionalText` (an existing free-text field) starts with "SIMULATED";
  - the binary logs a warning at start;
  - this ADR, COMPONENT_STATUS, the README and the CHANGELOG say so.
- **Deployment.** The simulator gets a lab certificate (`oam-pm`, in the compose `pki-init` and CI
  PKI lists), `deploy/docker/oam-pm.Dockerfile`, and a compose service with the ADR-0453 config
  mount. Its GUI config schema is derived like every other component's.

**Stubs, simplifications and non-conformance (disclosed):**

- **The PM file format is not TS 28.550's** (above).
- **No job ID in the `201`/`202` body.** The YAML declares no job identifier there and no
  `Location` header. The simulator adds a standard HTTP `location` header naming the job's
  `href`, so a consumer can address it. No JSON field is invented.
- **Rejected job fields.** `reportingMethod: streaming`, `schedule`, and subscription `filter`
  are answered `400` "not supported". Streaming (TS28532_StreamingDataMnS.yaml) is not
  implemented.
- **Ignored job fields.** `priority`, `reliability` and `streamTarget` are accepted and echoed,
  with no effect.
- **Subscription expiry.** `timeTick` makes a subscription expire after that many minutes. A
  repeated `subscribe` creates a new subscription rather than confirming the old one
  (TS 28.532 11.6.1.3.2 intends a refresh).
- **Inconsistent totals.** Subcounters are not constrained to sum or average to the total: each
  value is drawn independently from the same baseline.
- **PLMN and BWP not split.** The PLMN part of `_Filter` is not split (one lab PLMN). The `.PLMN`,
  `.BWP` and UE-type forms are not produced.
- **Not yet in the catalogue:** QoS flow retainability and maintainability (TS 28.554, for 6.9),
  the NRF measurements (TS 28.552 5.10, for 6.22), and MDT per-UE data (TS 37.320, for 6.18).
  Each is added with the analytic that needs it, after its own spec lookup. TS 37.320 is not in
  specs/.
- **Not real UPF data.** The GTP delay measurements could come from the real UPF
  (TS 28.552 5.4.7/5.4.9). Here they are simulated; measuring them in the UPF is left for later.
- **Not an NF.** It does not register with the NRF. The SA5 YAMLs declare no security scheme,
  so the routes are mTLS without OAuth2 tokens (`RouteAuth::None`).
- **No Helm chart** for the simulator yet: compose only.
- `MnSRoot` and `MnSVersion` are configured (`/3GPPManagement` and `XXX`, the YAML `servers`
  defaults). TS 32.158 4.4 was not consulted for a better version value.

**Verified (2026-12-04, this machine):** `oam_pm_simulator_tests`, 15/15 pass. They cover:
- the catalogue and config validation;
- job creation, `202`/`unsupportedList` and the rejections;
- file, `notifyFileReady` and download for a closed period;
- a reporting period of three granularity periods;
- deterministic values and the scenario multiplier;
- `notifyFilePreparationError`;
- subscription delete and `timeTick` expiry;
- `stopTime`;
- the job and subscription store bounds (`max_jobs`, `max_subscriptions`: `429` when full);
- the notification and job-list bodies read back through the generated `sa5_gen` types;
- the TS 23.288 6.2.3.2 flow over HTTP/2 + mTLS with an in-process NWDAF receiver;
- the real `oam-pm` binary creating a job and delivering `notifyFileReady` whose file downloads.

The full ctest suite was not run. The Docker image was not built.

**Rejected alternatives.**

- **A TS 28.550 file format written from memory.** Rejected: it is fabrication (CLAUDE.md
  guardrail 1). The user chose the disclosed project format (option b) over vendoring TS 28.550
  first (option a).
- **TS 28.532 streaming instead of files.** TS 23.288 6.2.3.2 is written against file reporting,
  and streaming's own payload (GPB/ASN.1 Performance Data Stream Units, TS 28.550 Annex C) is
  equally absent from specs/.
- **Generating the SA5 types into `sbi_generated`.** Shared type names (e.g. `Uri`, `DateTime`)
  would be disambiguated across source files and could rename existing SBI types.
- **Exporting the measurements from UERANSIM or the UPF.** UERANSIM has no OAM interface. The
  UPF can produce only the GTP measurements, and only with QoS monitoring, which is not
  implemented.
- **Hand-written DTOs.** Forbidden: the YAML exists.
