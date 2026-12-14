## ADR-0767: The AUSF stops and joins its NRF lifecycle thread before it exits

**Date:** 2026-12-13. **Status:** Accepted (maintainer-approved follow-up of ADR-0757, 2026-12-13: one NF per PR).

**Context.** ADR-0757 found that a detached NRF lifecycle thread can still be inside OpenSSL when
`main()` returns after SIGTERM and the exit handlers clean OpenSSL up; the UDR crashed that way in
the v0.3.2 ASan run. It disclosed that 24 other NFs start the same thread with
`std::thread(run_nrf_lifecycle, ...).detach()`. The NSSF, the BSF and the 5G-EIR followed in ADR-0764..0766 (open PRs). The AUSF is the next
(`nfs/ausf/src/main.cpp`). No AUSF crash has been observed; the pattern is the same.

**Decision:** The AUSF takes ADR-0757's pattern unchanged.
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
  `AusfShutdown.SigtermExitsPromptlyWhileTheNrfLifecycleThreadIsStillProbing` starts the AUSF with no
  NRF, so the thread is in its probe loop (about 30 s), sends SIGTERM and requires a normal exit with
  status 0 within 5 s (scaled for sanitizer builds, ADR-0617). It passes on main too, where the
  thread is detached; it fails if the thread is joined without ending on the stop request. It guards
  the new join, not the crash.
- *No NFDeregister on SIGTERM.* The AUSF sends none, so the NRF keeps the instance until its heartbeat
  expires. Unchanged here.
- *20 NFs still detach the thread* once this merges. Next in the agreed order: PCF.

**Rejected alternatives.**
- *All remaining NFs in one PR.* Against one subsystem per PR (CLAUDE.md working style), as in ADR-0757.
- *Exit with `_exit` / `std::quick_exit` after the io_context stops, or cancel the in-flight
  request.* Rejected in ADR-0757 for the reasons given there; nothing about the AUSF changes them.

**Verified.** Measured locally on 2026-12-13, in a Debug `--coverage` build of this branch
(targets `ausf`, `nrf`, `integration_tests`), with the UDR's test PostgreSQL (127.0.0.1:5437) and a
Valkey (127.0.0.1:6379) running, as CI provides them:
- `ctest -R Ausf`: 15 of 15 passed, the new test among them (3.18 s).
- The new test against main's `nfs/ausf/src/main.cpp` (detached thread): passed (2.34 s).
- The new test with this branch but the probe loop's sleep not stop-aware: failed (30.46 s for the
  run), the AUSF still running at the 5 s deadline.
- Syntax-only compile of `nfs/ausf/src/main.cpp`: the same 4 warnings as on main, none new.
- The AUSF exits at startup when Valkey is unreachable (`libs/nf-config` `redis.hpp`), so the new test, like the other
  AUSF integration tests, needs Valkey at 127.0.0.1:6379. Without it, it fails at its readiness
  wait, not on shutdown.
