## ADR-0788: The SMF stops and joins its NRF lifecycle thread before it exits

**Date:** 2026-12-13. **Status:** Accepted (maintainer-approved follow-up of ADR-0757, 2026-12-13: one NF per PR).

**Context.** ADR-0757 found that a detached NRF lifecycle thread can still be inside OpenSSL when
`main()` returns after SIGTERM and the exit handlers clean OpenSSL up; the UDR crashed that way in
the v0.3.2 ASan run. It disclosed that 24 other NFs start the same thread with
`std::thread(run_nrf_lifecycle, ...).detach()`. The NSSF, BSF, 5G-EIR, AUSF, PCF, UDM, NSACF, SMSF, NEF, UDSF, ADRF, DCCF, GMLC, LMF and TSCTSF followed in ADR-0764..0778, the AAnF, MFAF and NWDAF in ADR-0780..0782, and the SCP, UPF and AMF in ADR-0783..0785 (open PRs). The SMF is the next
(`nfs/smf/src/main.cpp`). No SMF crash has been observed; the pattern is the same.

**Decision:** The SMF takes ADR-0757's pattern unchanged.
- `run_nrf_lifecycle` takes a `std::stop_token`. Its NRF probe loop and its NFRegister retry loop
  sleep with `sbi_core::nrf::sleep_unless_stopped` and return on a stop request; its heartbeats use
  the stop-aware `sbi_core::nrf::run_heartbeats(client, reg, interval, stop)`.
- `main()` holds the thread as a `std::jthread`, which asks it to stop and joins it when `main()`
  returns, before the exit handlers run.
- No library change: `libs/sbi-core` already has both functions (ADR-0757).
- Only the NRF lifecycle thread changes here. The SMF's other threads: `pfcp_lifecycle_thread`
  (stopped by a flag set on the shutdown signal) and the optional `qos_mon_thread` are joined after
  `run_multi_threaded()`; the charging update queue (ADR-0668) is joined when it is destroyed; the
  Downlink Data Report thread, the SMF's other detached thread, moves to a joined queue in ADR-0789.
  The new `std::jthread` is declared before `pfcp_lifecycle_thread`, so it is stopped and joined
  after those explicit joins, when `main()` returns.

**Disclosed.**
- *Shutdown can wait for one NRF request*, as in ADR-0757: a request in flight is not cancelled, and
  the join waits for it, bounded by the client timeouts (connect 5 s, total 30 s by default).
- *The original race is not forced by a test*, as in ADR-0757. The new test
  `SmfShutdown.SigtermExitsPromptlyWhileTheNrfLifecycleThreadIsStillProbing` starts the SMF with no
  NRF, so the thread is in its probe loop (about 30 s), sends SIGTERM and requires a normal exit with
  status 0 within 5 s (scaled for sanitizer builds, ADR-0617). It passes on main too, where the
  thread is detached; it fails if the thread is joined without ending on the stop request. It guards
  the new join, not the crash.
- *The SMF takes about 3 s from SIGTERM to exit in this Debug `--coverage` build* (3.03, 3.07 and
  3.09 s, measured by starting the branch's binary with no NRF and timing SIGTERM to exit), against
  about 1.1 s for the other NFs. Up to 2 s of it is the PFCP lifecycle's UPF discovery: with no NRF it
  retries every 2 s with a plain `sleep_for` and checks its stop flag only between tries (its log
  shows "PFCP lifecycle stopping" ~1 s after the signal in that run). That is on main too (the new
  test took 4.40 s on main, 4.51 s here) and is not changed here; it leaves the new test about 2 s of
  margin under its 5 s bound in a plain build (sanitizer builds scale the bound, ADR-0617).
- *No NFDeregister on SIGTERM.* The SMF sends none, so the NRF keeps the instance until its heartbeat
  expires. Unchanged here.
- *7 NFs still detach the thread* once this merges. The SMF's Downlink Data Report thread moves to a joined queue separately (ADR-0789); the CHF's threads are ADR-0786.

**Rejected alternatives.**
- *All remaining NFs in one PR.* Against one subsystem per PR (CLAUDE.md working style), as in ADR-0757.
- *Exit with `_exit` / `std::quick_exit` after the io_context stops, or cancel the in-flight
  request.* Rejected in ADR-0757 for the reasons given there; nothing about the SMF changes them.

**Verified.** Measured locally on 2026-12-13, in a Debug `--coverage` build of this branch
(targets `smf`, `nrf`, `integration_tests`), with the UDR's test PostgreSQL (127.0.0.1:5437) and a
Valkey (127.0.0.1:6379) running:
- `ctest -R SmfShutdown`: 1 of 1 passed, the new test among them (4.51 s).
- `ctest -R Smf` (targets `smf`, `nrf`, `pcf`, `integration_tests`): 88 of 89 passed. The one failure,
  `N28SyEndToEnd.SpendingLimitStatusChangeReachesTheSmfThatOwnsTheSession`, was the environment: the
  CHF it starts exited at startup because its rating PostgreSQL (127.0.0.1:5434) was not running
  here. With that database started, the test passed alone (14.35 s).
- The new test against main's `nfs/smf/src/main.cpp` (detached thread): passed (4.40 s).
- The new test with this branch but the probe loop's sleep not stop-aware: failed (30.65 s for the
  run), the SMF still running at the 5 s deadline.
- The new test after rebuilding this branch: passed (4.53 s).
- The SMF binary of this branch, started by hand with no NRF and sent SIGTERM 1 s after its SBI
  port opened: exit status 0 after 3.03, 3.07 and 3.09 s (see Disclosed).
- Syntax-only compile of `nfs/smf/src/main.cpp`: the same 15 warnings as on main, none new.
