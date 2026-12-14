## ADR-0774: The ADRF stops and joins its NRF lifecycle thread before it exits

**Date:** 2026-12-13. **Status:** Accepted (maintainer-approved follow-up of ADR-0757, 2026-12-13: one NF per PR).

**Context.** ADR-0757 found that a detached NRF lifecycle thread can still be inside OpenSSL when
`main()` returns after SIGTERM and the exit handlers clean OpenSSL up; the UDR crashed that way in
the v0.3.2 ASan run. It disclosed that 24 other NFs start the same thread with
`std::thread(run_nrf_lifecycle, ...).detach()`. The NSSF, BSF, 5G-EIR, AUSF, PCF, UDM, NSACF, SMSF, NEF and UDSF followed in ADR-0764..0773 (open PRs). The ADRF is the next
(`nfs/adrf/src/main.cpp`). No ADRF crash has been observed; the pattern is the same.

**Decision:** The ADRF takes ADR-0757's pattern. Its `run_nrf_lifecycle` differs from the UDR's in
shape (a configurable heartbeat, a profile with `nfServices`, its own retry log line); that stays
as it is, and only the stop handling is added. The heartbeat stays configurable: `heartBeatTimer`
is the configured `heartbeat_seconds`, and the heartbeats run every half of it.
- `run_nrf_lifecycle` takes a `std::stop_token`. Its NRF probe loop and its NFRegister retry loop
  sleep with `sbi_core::nrf::sleep_unless_stopped` and return on a stop request; its heartbeats use
  the stop-aware `sbi_core::nrf::run_heartbeats(client, reg, interval, stop)`.
- `main()` holds the thread as a `std::jthread`, which asks it to stop and joins it when `main()`
  returns, before the exit handlers run.
- No library change: `libs/sbi-core` already has both functions (ADR-0757).

**Disclosed.**
- *Shutdown can wait for one NRF request*, as in ADR-0757: a request in flight is not cancelled, and
  the join waits for it, bounded by the client timeouts (connect 5 s, total 30 s by default).
- *The original race is not forced by a test*, as in ADR-0757. The new test
  `AdrfShutdown.SigtermExitsPromptlyWhileTheNrfLifecycleThreadIsStillProbing` starts the ADRF with no
  NRF, so the thread is in its probe loop (about 30 s), sends SIGTERM and requires a normal exit with
  status 0 within 5 s (scaled for sanitizer builds, ADR-0617). For the other NFs the same test passes
  on main too, where the thread is detached, and fails if the thread is joined without ending on the
  stop request; for the ADRF both were measured later the same day with a local Doris (see Verified): the
  same holds. It guards the new join, not the crash.
- *No NFDeregister on SIGTERM.* The ADRF sends none, so the NRF keeps the instance until its heartbeat
  expires. Unchanged here.
- *13 NFs still detach the thread* once this merges. Next in this batch: DCCF, GMLC, LMF, TSCTSF.

- *Other ADRF threads.* The reaper and sweeper threads were already joined after
  `run_multi_threaded()` returns; the lifecycle `jthread` is joined after them, at the return. The
  ADRF also starts one detached thread per retrieval subscription to send the initial notification
  (around line 1402 of `nfs/adrf/src/main.cpp` on main). It is not the NRF lifecycle and is
  unchanged; whether it can meet the same exit-time race was not examined.
- *The new test needs Doris*, like every other ADRF integration test, because the ADRF exits at
  startup without its data record store. It was first run without Doris (all failed at startup),
  then with a local Doris, where it passed (see Verified).

**Rejected alternatives.**
- *All remaining NFs in one PR.* Against one subsystem per PR (CLAUDE.md working style), as in ADR-0757.
- *Exit with `_exit` / `std::quick_exit` after the io_context stops, or cancel the in-flight
  request.* Rejected in ADR-0757 for the reasons given there; nothing about the ADRF changes them.

**Verified.** Locally on 2026-12-13, in a Debug `--coverage` build of this branch (targets `adrf`, `nrf`,
`integration_tests`): the build and a syntax-only compile of `nfs/adrf/src/main.cpp` (the same 3
warnings as on main, none new). **The new test was not run successfully here:** the ADRF exits at
startup when its data record store, Apache Doris, is unreachable, and this host runs no Doris.
- `ctest -R Adrf`: 23 selected; 20 failed, each with the ADRF logging "data record store (Doris) is
  unreachable at startup -- exiting" (20 such lines), the new test among them (it never saw the ADRF
  answer); 3 skipped by their own checks for Doris or Kafka.
- The three-way measurement the other NFs have (this branch, main's detached thread, a probe sleep
  that ignores stop) could not be made for the ADRF; each run failed at the readiness wait.
- CI runs Doris; the new test's result there is the first real one.

**Verified with Doris** (added 2026-12-13, same branch, same Debug `--coverage` build). A local Apache
Doris (`apache/doris:all-in-one-4.1.3`, the ADRF's `nfs/adrf/schema.doris.sql` applied) and the ADRF's
test PostgreSQL were started for this run:
- `ctest -R Adrf`: 23 selected; **21 passed, 0 failed, 2 skipped**. The skips are
  `Adrf.StorageSubscriptionThroughTheDccfStoresSourceData` and
  `NwdafPhaseC.AdrfStoresNwdafCollectedDataThroughDataManagement`, both by their own check for a Kafka
  broker (none here), not Doris.
- The new test on this branch: passed (2.35 s), and 2.38 s after a rebuild.
- The new test against main's `nfs/adrf/src/main.cpp` (detached thread): passed (2.39 s).
- The new test with this branch but the probe loop's sleep not stop-aware: failed (30.49 s for the
  run), the ADRF still running at the 5 s deadline.
- So the ADRF now has the same three-way result as the other NFs in this series. The earlier
  no-Doris results above are kept as the record of that run.

