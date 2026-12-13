## ADR-0765: The BSF stops and joins its NRF lifecycle thread before it exits

**Date:** 2026-12-13. **Status:** Accepted (maintainer-approved follow-up of ADR-0757, 2026-12-13: one NF per PR).

**Context.** ADR-0757 found that a detached NRF lifecycle thread can still be inside OpenSSL when
`main()` returns after SIGTERM and the exit handlers clean OpenSSL up; the UDR crashed that way in
the v0.3.2 ASan run. It disclosed that 24 other NFs start the same thread with
`std::thread(run_nrf_lifecycle, ...).detach()`. The NSSF followed in ADR-0764 (open PR). The BSF is the next
(`nfs/bsf/src/main.cpp`). No BSF crash has been observed; the pattern is the same.

**Decision:** The BSF takes ADR-0757's pattern unchanged.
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
  `BsfShutdown.SigtermExitsPromptlyWhileTheNrfLifecycleThreadIsStillProbing` starts the BSF with no
  NRF, so the thread is in its probe loop (about 30 s), sends SIGTERM and requires a normal exit with
  status 0 within 5 s (scaled for sanitizer builds, ADR-0617). It passes on main too, where the
  thread is detached; it fails if the thread is joined without ending on the stop request. It guards
  the new join, not the crash.
- *No NFDeregister on SIGTERM.* The BSF sends none, so the NRF keeps the instance until its heartbeat
  expires. Unchanged here.
- *22 NFs still detach the thread* once this merges. Next in the agreed order: EIR, AUSF, PCF, one PR each.

**Rejected alternatives.**
- *All remaining NFs in one PR.* Against one subsystem per PR (CLAUDE.md working style), as in ADR-0757.
- *Exit with `_exit` / `std::quick_exit` after the io_context stops, or cancel the in-flight
  request.* Rejected in ADR-0757 for the reasons given there; nothing about the BSF changes them.

**Verified.** Measured locally on 2026-12-13, in a Debug `--coverage` build of this branch
(targets `bsf`, `nrf`, `integration_tests`):
- `ctest -R Bsf`: 12 of 12 passed, the new test among them (2.25 s).
- The new test against main's `nfs/bsf/src/main.cpp` (detached thread): passed (2.27 s).
- The new test with this branch but the probe loop's sleep not stop-aware: failed (32.36 s for the
  run), the BSF still running at the 5 s deadline.
- Syntax-only compile of `nfs/bsf/src/main.cpp`: the same 3 warnings as on main, none new.
