## ADR-0770: The NSACF stops and joins its NRF lifecycle thread before it exits

**Date:** 2026-12-13. **Status:** Accepted (maintainer-approved follow-up of ADR-0757, 2026-12-13: one NF per PR).

**Context.** ADR-0757 found that a detached NRF lifecycle thread can still be inside OpenSSL when
`main()` returns after SIGTERM and the exit handlers clean OpenSSL up; the UDR crashed that way in
the v0.3.2 ASan run. It disclosed that 24 other NFs start the same thread with
`std::thread(run_nrf_lifecycle, ...).detach()`. The NSSF, BSF, 5G-EIR, AUSF, PCF and UDM followed in ADR-0764..0769 (open PRs). The NSACF is the next
(`nfs/nsacf/src/main.cpp`). No NSACF crash has been observed; the pattern is the same.

**Decision:** The NSACF takes ADR-0757's pattern unchanged.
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
  `NsacfShutdown.SigtermExitsPromptlyWhileTheNrfLifecycleThreadIsStillProbing` starts the NSACF with no
  NRF, so the thread is in its probe loop (about 30 s), sends SIGTERM and requires a normal exit with
  status 0 within 5 s (scaled for sanitizer builds, ADR-0617). It passes on main too, where the
  thread is detached; it fails if the thread is joined without ending on the stop request. It guards
  the new join, not the crash.
- *No NFDeregister on SIGTERM.* The NSACF sends none, so the NRF keeps the instance until its heartbeat
  expires. Unchanged here.
- *17 NFs still detach the thread* once this merges. Next in the agreed order: SMSF, NEF, UDSF, one PR each.

- *The NSACF's periodic-reporting thread is unchanged.* It was already a joined `std::thread`
  stopped through `on_shutdown_signal` (ADR-0394), joined after `run_multi_threaded()` returns; the
  lifecycle `jthread` is joined after it, at the return.

**Rejected alternatives.**
- *All remaining NFs in one PR.* Against one subsystem per PR (CLAUDE.md working style), as in ADR-0757.
- *Exit with `_exit` / `std::quick_exit` after the io_context stops, or cancel the in-flight
  request.* Rejected in ADR-0757 for the reasons given there; nothing about the NSACF changes them.

**Verified.** Measured locally on 2026-12-13, in a Debug `--coverage` build of this branch
(targets `nsacf`, `nrf`, `integration_tests`), with the UDR's test PostgreSQL (127.0.0.1:5437) and a
Valkey (127.0.0.1:6379) running:
- `ctest -R Nsacf`: 9 of 9 passed, the new test among them (2.38 s).
- The new test against main's `nfs/nsacf/src/main.cpp` (detached thread): passed (2.43 s).
- The new test with this branch but the probe loop's sleep not stop-aware: failed (30.53 s for the
  run), the NSACF still running at the 5 s deadline.
- Syntax-only compile of `nfs/nsacf/src/main.cpp`: the same 4 warnings as on main, none new.
