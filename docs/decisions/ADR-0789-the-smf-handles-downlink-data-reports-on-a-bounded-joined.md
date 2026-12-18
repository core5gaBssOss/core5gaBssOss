## ADR-0789: The SMF handles Downlink Data Reports on a bounded, joined queue instead of a detached thread each

**Date:** 2026-12-13. **Status:** Accepted (maintainer- and user-approved 2026-12-13: Q1 a bounded
queue whose overflow is logged and counted and not acted on; Q2 on stop, queued reports are dropped
and the one in flight finishes; the existing `ChargingUpdateQueue` class reused as a second
instance keyed by CP-SEID, not renamed).

**Context.** On a PFCP Session Report Request carrying a Downlink Data Report (TS 23.502 4.2.3.3
steps 2a-3a, ADR-0660), the SMF's PFCP handler started a detached `std::thread` per report, which
looked the session up, sent the N1N2MessageTransfer to the AMF and, on the answer, updated the
session and possibly sent an N4 Session Modification (discard on UE unreachable). The detached
thread captured `main()`'s locals by reference, on the stated basis that the SMF "never
terminates" -- no longer true since ADR-0353 (`main()` returns on SIGTERM). After SIGTERM such a
thread could still be using `pfcp_peer`, `sm_contexts` or the AMF client while they were destroyed,
or be inside OpenSSL during the exit handlers (the race ADR-0757 found in the UDR). It was also
unbounded: one thread per report. Found in the ADR-0757 follow-up survey of the SMF.

**Decision:**
- A second `smf::ChargingUpdateQueue` instance, `dl_report_queue`, keyed by the report's CP-SEID
  (`std::to_string(header.seid)`): reports of one session run in order, sessions in parallel. The
  class is reused unchanged and keeps its name (it is a keyed, bounded worker queue; ADR-0668).
- Bounded by configuration (guardrail 8; resource limits, not 3GPP values): `dl_report_workers`
  (default 16, clamped 1..1024) and `dl_report_queue_bound` (default 1024, minimum 1) in
  `config/smf.json`; `deploy/docker/lab/config/smf.json`, `deploy/helm/smf/files/smf.json` and
  `gui/web/src/schemas/nf-config/smf.schema.json` regenerated (all three `--check` runs pass).
- Q1, queue full: the report is not acted on; `spdlog::error` and the counter
  `smf_dl_data_reports_dropped_total` record it. The PFCP Session Report Response is sent as before.
- Q2, stop: `dl_reports_stopping` is set by the shutdown signal; every task checks it first and
  returns at once, so queued reports are dropped. The task in flight finishes (its AMF request and
  any N4 modification complete), and the queue's destructor joins the workers when `main()` returns.
  The queue is declared after everything the tasks reference, so it is joined before those are
  destroyed.
- The task body (session lookup, `dl_paging::decide`, N2 SM information, N1N2MessageTransfer, the
  answer handling) is unchanged apart from the stop check.
- New test `SmfDlDataPaging.SigtermWaitsForTheDownlinkDataReportInFlightAndExitsCleanly`
  (`tests/integration/test_smf_dl_data_paging.cpp`): a stand-in AMF holds its 202 for 4 s; SIGTERM
  goes to the SMF as soon as the AMF has the N1N2MessageTransfer. The SMF must still be running when
  the AMF answers (its worker joined, not abandoned) and then exit with status 0.

**Disclosed.**
- *A dropped report on a full queue is not retried by the SMF.* Whether the UPF sends another
  Downlink Data Report for the same session while buffering continues (TS 29.244 report triggering)
  was not verified here; if it does not, a drop leaves that UE unpaged until the next trigger.
- *A Downlink Data Report queued at SIGTERM is dropped*, by design (Q2); the UPF's buffered data is
  not discarded by the SMF on the way out.
- *Waiting for the report in flight can hold SIGTERM* for as long as the AMF request (and an N4
  modification) take, bounded by the HTTP client's and PFCP's own timeouts.
- *`smf_dl_data_reports_dropped_total` is a new metric* outside TS 28.552; it is an implementation
  counter.
- *The usage-report queue is unchanged here.* Its own queue-full behaviour (the dropped usage report)
  is a separate, pending decision.

**Rejected alternatives.**
- *Keep the detached thread, capture by value.* `pfcp_peer`, `sm_contexts` and the AMF client cannot
  be copied, and the exit-time race would remain.
- *Run the report on the PFCP handler's thread.* It sends PFCP messages and waits for answers; doing
  that on the thread that reads PFCP deadlocks (the rule the usage branch already follows).
- *Drain every queued report on stop.* Holds SIGTERM for an unbounded number of AMF round trips; the
  user chose to drop them (Q2).
- *A new queue class.* `ChargingUpdateQueue` already has the keyed, bounded semantics; renaming it
  would touch ADR-0668's code for no behaviour change.

**Verified.** Measured locally on 2026-12-13 in a Debug `--coverage` build of this branch (targets
`smf`, `nrf`, `pcf`, `chf`, `integration_tests`), with the UDR's test PostgreSQL, the CHF rating
PostgreSQL and a Valkey running:
- `ctest -R SmfDlDataPaging`: 8 of 8 passed in each of 3 runs; the new test 12.35-12.37 s (4 s of it
  is the AMF's hold), the existing end-to-end paging test 8.35-8.38 s.
- The new test against main's `nfs/smf/src/main.cpp` (detached thread): failed in each of 3 runs
  (8.37-8.42 s) with "smf exited while its N1N2MessageTransfer was still open".
- The new tests after rebuilding this branch: 8 of 8 passed.
- `ctest -R Smf`: 87 of 89 passed. Both failures were the environment, Apache Doris not running here:
  `N28SyEndToEnd.SpendingLimitStatusChangeReachesTheSmfThatOwnsTheSession` (the CHF it starts exits
  when its direct-insert CDR sink is unreachable) passed when rerun with the CHF in event-bus mode
  (`CHF_CDR_DIRECT_INSERT=false`, unreachable broker; 34.89 s);
  `NwdafUeCommunicationSmf.ASubscriptionStartsAndItsDeletionStopsTheSmfCollection` (the NWDAF exits
  without its Doris feature store) was not rerun here, as Doris had been stopped; CI runs Doris.
- Syntax-only compile of `nfs/smf/src/main.cpp`: the same 15 warnings as on main, none new.

**Update (2026-12-18): teardown order, after a TSan report in train 3.**

- **Report:** CI TSan, run 49193313708, test
  `SmfDlDataPaging.SigtermWaitsForTheDownlinkDataReportInFlightAndExitsCleanly`. A data race:
  `pthread_cond_destroy` in `ChargingUpdateQueue::Shard::~Shard` against `pthread_cond_signal`
  in `ChargingUpdateQueue::enqueue`.
- **Cause:** the PFCP receive thread calls `enqueue` from the session-report handler.
  `pfcp_peer` is declared before both queues, so it outlived them: a report could arrive while a
  queue was being destroyed.
- **Fix:** `ChargingUpdateQueue::close()` (idempotent; refuses later enqueues; drains and joins
  the workers) and `PfcpPeer::stop()` (idempotent; joins the receive thread). `main()` now runs,
  in order:
  1. `dl_report_queue.close()` while PFCP still runs, so the Downlink Data Report in flight gets
     its Session Modification Response;
  2. `pfcp_peer.stop()`;
  3. `charging_update_queue.close()`, which still drains every usage report received before step
     2 to the CHF.
- **Rejected order: close both queues first, then stop PFCP.** Usage reports arriving during the
  drain would have been refused, a charging-visible loss that `main` does not have.
- **Disclosed:**
  - A usage task whose CHF answer requires a Session Modification at shutdown now waits out the
    PFCP retries (TS 29.244 6.4, T1 x N1) instead of receiving a response.
  - A Downlink Data Report refused during shutdown is logged at info level and is not counted in
    `smf_dl_data_reports_dropped_total`.
- **Verified** (local TSan build: Debug, `5GC_ENABLE_TSAN`, `setarch -R`, `ctest -j1`):
  - before the fix (c483c595): the test failed 3 of 3 runs with CI's report;
  - after the fix: no `ChargingUpdateQueue` race in 3 runs of `ctest -R SmfDlDataPaging`;
  - in one of those runs the test failed on a different race, OpenSSL's internal `match_key`,
    reached through `OAuth2Client::fetch_token` from two lifecycle threads;
  - that race is suppressed in a separate PR (ADR-0239 update); with that suppression,
    `ctest -R SmfDlDataPaging` passed 2/2 in 3 of 3 runs.
