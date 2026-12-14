## ADR-0744: Every release is qualified by a 10M-CDR UERANSIM end-to-end run with 100,000 provisioned subscribers

**Date:** 2026-12-05. **Status:** Proposed.

**Context.** Earlier charging load figures (ADR-0337, ADR-0340) came from `cdr-traffic-gen`, which
posts charging requests straight to the CHF and bypasses the RAN, AMF, SMF and UPF. The maintainer
asked for evidence at scale through the whole path. The first such run reached 10M CDRs on
2026-12-05 and found five defects on its way, fixed in ADR-0668 to ADR-0672.

**Decision (maintainer, 2026-12-05).**

1. **Every release gets a run.** Starting with v0.3.0, each release is qualified by one UERANSIM
   end-to-end run:
   - 100,000 subscribers provisioned through the BSS provisioning API (ADR-0382);
   - traffic until 10,000,000 CDRs are in Doris.
   The run builds from the release tag.
2. **It runs on the permanent test machine, mastermind-007,** which is not a CI runner. A second,
   current-generation machine may run it as well when it is free; both results are then
   published.
3. **What is published.** The release notes and the README section "End-to-end scale test — every
   release" give the measured results:
   - CDR totals;
   - sequence gaps;
   - lost rows;
   - sustained rate in 10-minute windows;
   - the machine;
   - disclosures.
   Nothing is extrapolated. The run directory keeps the scripts, the NF configuration and the
   commits used, so runs compare across releases.
4. **The data is cleaned between runs.** After a run is frozen and reported, its CDR data is
   deleted if storage allows, so the next release starts from zero. The subscribers stay.

**Rejected alternatives.**

- *`cdr-traffic-gen` only.* It is faster and cheaper, but proves nothing about the AMF, SMF and UPF
  or the N4 usage reporting that produces the CDRs.
- *Run it in CI.* A 10M run takes hours of a whole machine, and CI already runs on developer
  machines (ADR-0572 B10).

**Limits, disclosed in every run's results.**

- **The concurrent load is small.** At most 500 UEs are attached at once, on 10 simulated gNBs.
  100,000 is the provisioned subscriber count, not concurrent load.
- **The traffic is uplink ICMP.** On the first run, echo replies did not reach the UE.
- **Lab settings are used:** CDR batching, one shared test K/OPc, a zero-rated tariff.
- **It is not a production capacity claim.**

**First run, the baseline** (2026-12-04 20:02 to 2026-12-05 17:14 IST, pre-v0.3.0 build on
mastermind-007):

- **CDRs:** 10,008,711 (4,136 Create, 10,004,575 Update), from 2,132 charging sessions.
- **Integrity:** 0 sequence gaps, 0 lost rows.
- **Rate:** about 285 CDR/s sustained on the final build (10-minute windows 272–308).
- **Disclosures:**
  - The total built up over four rounds while ADR-0668 to ADR-0672 were fixed.
  - UERANSIM v3.3.0's gNB crashed twice under load, leaving 50 UEs idle for the last ~4.5 h.

**Update 2026-12-06 (v0.3.x qualification run; results pending).**

1. **The target is set per release and never shrinks** (maintainer decision, 2026-12-05). For
   v0.3.x it is:
   - 15,000,000 CDRs;
   - 200,000 **fresh** subscribers, provisioned for this run;
   - a 50/50 split of consumer prepaid and enterprise postpaid.

   This supersedes the 10M CDRs, the 100,000 subscribers and "the subscribers stay" in decisions
   1 and 4 above. The title keeps the baseline's figures.
2. **What this run qualifies.** The rule stays: the run builds from the tag. This run was built
   from `f24e17f8`, the head of the v0.3.0 bump PR #150, plus a local merge of the AMF fix (PR
   #125, later #152).
   - `f24e17f8`'s `nfs/` and `libs/` are identical to tag v0.3.0 (`88f7fd8d`, the squash merge
     of #150).
   - The run's AMF source is the one #152 merged (`a3bbd720`): the sha256 of
     `nfs/amf/src/ngap_task.cpp` is `b853f2ae…`. Between v0.3.0 and #152, that file is the only
     change in `nfs/` or `libs/`.
   - Tag v0.3.1 (`03d19454`) is identical to the run's tree in `nfs/` and `libs/`.
   - The binaries report version 0.3.0.

   So the run qualifies v0.3.1's code.
3. **Requirements for the next run**, from what this run hit:
   - Check the multi-UE AMF before the run starts.
   - The stop script stops processes by their recorded PIDs, never `pkill` by name. An incident
     at about 17:27Z on this run came from the stop script.
   - Turn Docker's userland-proxy off. `docker-proxy` took about 34% of a core in the profile.
   - Run on two slices (ADR-0751).

**v0.3.x run, 2026-12-06, on TESTMASTER** (hostname mastermind-007, runner `TESTMASTER-007`; 8
cores; results pending, `[TBD]` until the run is
frozen):

- **Build:** Release, `BUILD_TESTING=OFF`.
  - `vcpkg_installed` was copied from the 10M run's build, because the onnxruntime 1.23.2
    download returns 404 (ADR-0663).
  - UERANSIM fork `34f8db07`.
  - Fresh lab PKI from `scripts/gen-lab-pki.sh`.
- **Provisioning:** 200,000 of 200,000 orders through the BSS saga (`POST
  /provisioning/v1/customerOrder`, concurrency 64), 14:03:41Z to 14:18:46Z. All returned HTTP
  201, with 0 failures.

  | Segment | Orders/s | p50 (ms) | p95 (ms) | p99 (ms) | Max (ms) |
  |---|---|---|---|---|---|
  | Consumer | 224.2 | 302 | 379 | 1053 | 3375 |
  | Enterprise | 219.1 | 297 | 376 | 1151 | 4144 |

  - The baseline's 100,000 subscribers were kept, on a disjoint IMSI range (maintainer's choice).
  - 50 family shared buckets were created by SQL, because TMF654 has no `POST /bucket`.
- **Catalogue:**
  - One Active priced offering (10), with one price (14): ratingGroup [1,2], 0.01 MB grant,
    0.001 EUR (the ADR-0309 bundle).
  - Older offerings and prices were retired by SQL `UPDATE`, because TMF620 has no `PATCH`. The
    maintainer approved this; it bypasses the API.
- **Traffic:** started 2026-12-06T14:36:13Z.
  - Ping: 1,400 B every 50 ms.
  - Voice: 60 s RTP calls with simulated media and no SIP.
- **Segments:**

  | Segment | UEs / gNBs | Window (UTC) | CDR/s |
  |---|---|---|---|
  | 1 | 500 / 10 | 14:41:16 to 16:26:32 | 127.0 |
  | 2 | 620 (120 added at 16:32) | 16:33:33 to 16:44:36 | 115.2 |
  | 3 (degraded) | 620 launched, 3 gNB crashes | 16:44:36 to 17:33:56 | 100.5 (297,564 in 2,960 s) |
  | 4 (relaunch2) | 250 fresh UEs / 10 fresh gNBs; 238 live data UEs and 39 IMS UEs | 17:36:57 to 17:47:58 | 176.3 (116,530 in 661 s) |

  - Relaunch2 started at 17:34:31Z. At that point the total was 1,254,636 CDRs.
  - At 17:47:58Z the total was 1,388,993 CDRs: 1,137,414 for rating group 1 and 251,579 for
    rating group 2.
  - During relaunch2 the host CPU was us 36.2, sy 28.8, id 31.0, wa 4.2.
  - The final count, end time, later segment rates, sequence gaps, lost rows and 10-minute
    windows are `[TBD]`.
- **Profile, measured 14:52 to 15:05Z:**
  - Host CPU: us 41.7, sy 30.5, id 25.5, wa 2.0. No resource was saturated.
  - Per process, as a share of one core: Doris BE 46%, Doris FE 39%, one postgres backend 44%,
    chf 33%, `docker-proxy` about 34%.
  - No postgres lock waits. `COMMIT` was the top sampled statement.
- **Inference, not measured (superseded):** an early reading took the per-CDR reserve,
  unreserve and debit with `synchronous_commit` on as the cap on the rate. The 10M baseline's
  ~285 CDR/s used zero-rated prices, and `finalize_subscriber_balance` returns early when nothing
  is reserved; that second point comes from reading the code, not from a measurement.
- **Inference, not measured (current):** relaunch2 ran fewer UEs, all of them live, and had no
  uplink traffic from dead UEs. Its rate was higher than every earlier segment's. So the
  per-CDR charging chain was not the only cap. Uplink traffic from dead UEs, through gNB error
  logging and system CPU, and the extra UEs also cost throughput.
- **Finding: few UEs carried traffic.** Only about 100 to 170 of the 620 UEs produced CDRs, and
  the rate did not scale with the number of live UEs.
  - UERANSIM UEs lose their radio link under load. After a radio link failure a UE sends a
    GUTI-based mobility registration update (TS 24.501 5.5.1.3.2, cases a and f). The AMF
    ignored it, so those UEs never recovered.
  - This cause was found after the run. The fix is PR #159 (ADR-0754), which is not in v0.3.1.
  - gNBs crashed at 16:00Z (9), 16:56Z (7) and about 17:24Z (2).
  - The stop-script incident at about 17:27Z left a discarded relaunch1 (IMSI 1000–1124 and
    101000–101124). Its CDRs are in the count.
- **Limits found** (also in the v0.3.0 release notes):
  - The SMF sends no `pDUSessionChargingInformation` (fix: ADR-0753, open PR #154).
  - The CHF uses only an offering's first price (fix: ADR-0752, #153, merged to main after the
    run on 2026-12-07; not in v0.3.1).
  - The CHF rates by the first matching offering, not by the subscriber's product.
  - One slice only (ADR-0751).
  - The AMF ignores the mobility registration update after a radio link failure (fix: ADR-0754,
    #159, not in v0.3.1).
  - Not exercised: phase 2 per-call voice, roaming, throttling and bill generation.
- **Correction to the baseline:** the 10M run used an AMF from the `e2e-run` branch, not one from
  a released tag. It also ran on a host named mastermind-007, but two laptops now carry that
  hostname: TESTMASTER (this run) and MASTERMIND-007 (CI runner `5gc-lab-host`). Which physical
  laptop ran the baseline is not recorded.

**v0.3.1 run results (frozen 2026-12-12, TESTMASTER; replaces the `[TBD]` items above).**

- **Final count:** 19,316,168 run CDRs (rating group 1: 15,049,145; rating group 2: 4,267,023),
  from 2026-12-06T14:36:13Z to 2026-12-10T14:11:15Z. 280 of them come from the discarded
  relaunch1.
- **15M cut-off:** the 15,000,000th row at 2026-12-07T16:26:46Z; 161.2 CDR/s from the start,
  166.9 CDR/s from relaunch2.
- **Sequence gaps and duplicates:** 0, over 1,428 charging data references (`final-check.sh`,
  2026-12-11T18:20Z). CHF counters were lost in a reboot, so this is a Doris-only check.
- **The tail:** the rate stepped down at 2026-12-07T19:18Z from about 176/s to about 10.6/s and
  stayed there until 2026-12-10T14:11Z, after the 15M cut-off. In the 20 minutes around the drop
  the SMF logged 14,648 PFCP Session Modification timeouts and 4,864 retry exhaustions.
  - **Root cause (found in code):** the SMF's PFCP sequence number was a 32-bit counter that never
    wrapped, while the header carries 24 bits (TS 29.244 7.2.2). After 2^24 requests every
    response was unmatched, so every modification timed out. Fixed by ADR-0758 (#171), released
    in v0.3.3.
  - Traffic ending at 2026-12-08T17:35:16Z was relaunch2's planned duration, not a fault.
- **Disclosures:** about 300,000 subscribers were in the database (the baseline's 100,000 were
  kept); the binaries report 0.3.0 while `nfs/` and `libs/` are v0.3.1's; `vcpkg_installed` was
  reused. The run's raw logs (26.4 GB) were deleted on 2026-12-13 at the maintainer's choice; their
  sha256 values and the measured numbers are in `RAW-LOGS-DELETED.txt` in TESTMASTER's
  `~/qualification-evidence/v0.3.1/`.

**v0.3.2 run (2026-12-12 to 2026-12-14, TESTMASTER): v0.3.2 plus the ADR-0758 SMF fix.**

- **Build:** tag v0.3.2 (2,810/2,810 targets, 0 failed), with the SMF rebuilt from #171
  (`3e6931a2`); fresh lab PKI; UERANSIM fork `34f8db07`.
- **Provisioning:** 200,000 fresh subscribers (IMSI 999700300000001 to 999700300200000), 0
  failures, 10:44:02Z to 11:01:07Z on 2026-12-12. Consumer 194.0 orders/s (p95 660 ms),
  enterprise 197.6 orders/s (p95 673 ms).
- **Traffic:** 250 UEs on 10 gNBs (100 consumer data, 25 consumer voice, 100 enterprise data, 25
  enterprise voice), started 2026-12-12T11:37:28Z, stopped by the maintainer at
  2026-12-14T07:29:29Z. Uplink only (UPF downlink 0, as in v0.3.1). One slice (ADR-0751 not yet
  applied).
- **Results** (evidence: TESTMASTER `~/qualification-evidence/v0.3.2/`, 59 files with
  `MANIFEST.sha256`, including `ANALYSIS.md`):

  | Check | Result |
  |---|---|
  | Run CDRs | **21,093,963** (rating group 1: 17,376,351; rating group 2: 3,717,612) |
  | Milestones | 15M at 2026-12-13T19:15:09Z; 17.5M at 2026-12-14T00:15:02Z |
  | Octets, CDR vs UPF | 1,018,324,636,358 = 1,018,324,636,358, difference 0 (280 refs / 277 TEIDs) |
  | Sequence gaps / duplicates | 0 / 0, over 1,768 charging data references |
  | PFCP | 340 establishments, 21,115,190 modifications; 0 timeouts, 0 retry exhaustions |
  | 2^24 crossing | Sx Report sequence 16777214, 16777215, 0, 1, 2 at 2026-12-13T22:42:48Z; the next Nchf Update and N4 Modification succeeded; 0 warnings or errors within ±200k N4 requests |
  | SMF to CHF timeouts (5 s client timeout) | 1,526 in total |

- **Reconciliation of the CHF counters with the rows** (`ANALYSIS.md`): CHF create + update =
  21,116,716; rows added during this CHF's life = 21,115,190. The difference, 1,526, equals the
  timeout count: the SMF retries a timed-out Update with the same invocation sequence number and
  the retransmission indicator set, the CHF processes and counts both, and the Doris unique key
  keeps one row. The remaining 21,227 rows outside the run filter equal the pre-run smoke traffic
  exactly (rating group 1: 40 creates + 17,233 updates; rating group 2: 20 + 3,934). No CDR loss
  was found. One counter, `chf_rating_grant_total`, is 44 above create + update; unexplained,
  disclosed.
- **Timeout bursts** (pressure log from 2026-12-13T10:21Z, covering 17 bursts and 393 of the 1,526
  timeouts): every dirty-page spike of 300 MB or more (9 of 1,265 minutes) and every reclaim storm
  during traffic (3 of 3) fell on a burst; Postgres checkpoint syncs of 1.5 s or more were 16x more
  frequent around bursts. Ranked cause: writeback and reclaim surges on the single shared disk
  stalling the charging Postgres commits past the SMF's 5 s timer; 51 timeouts are unattributed.
  Which process dirtied the pages is not in the evidence.
- **Requirements for the next run:** per-process disk statistics (`pidstat -d`) and 1 s `iostat`;
  Postgres `log_checkpoints` and `log_min_duration_statement`; start the pressure logger with the
  traffic; restart the watcher on its periodic exit (it did not relaunch from 2026-12-13T16:24Z to
  2026-12-14T01:31Z; the samplers ran throughout).
- **Disclosed:** the raw-log sha256 values were taken before the NFs stopped, so a few shutdown
  lines were added after hashing; the run's database rows and raw logs were deleted after the
  evidence was saved (maintainer's cleanup, 2026-12-14).
