## ADR-0778: The TSCTSF stops and joins its NRF lifecycle thread before it exits

**Date:** 2026-12-13. **Status:** Accepted (maintainer-approved follow-up of ADR-0757, 2026-12-13: one NF per PR).

**Context.** ADR-0757 found that a detached NRF lifecycle thread can still be inside OpenSSL when
`main()` returns after SIGTERM and the exit handlers clean OpenSSL up; the UDR crashed that way in
the v0.3.2 ASan run. It disclosed that 24 other NFs start the same thread with
`std::thread(run_nrf_lifecycle, ...).detach()`. The NSSF, BSF, 5G-EIR, AUSF, PCF, UDM, NSACF, SMSF, NEF, UDSF, ADRF, DCCF, GMLC and LMF followed in ADR-0764..0777 (open PRs). The TSCTSF is the next
(`nfs/tsctsf/src/main.cpp`). No TSCTSF crash has been observed; the pattern is the same.

**Decision:** The TSCTSF takes ADR-0757's pattern. Its `run_nrf_lifecycle` has no NRF probe loop:
it goes straight to NFRegister, retrying every 5 s, then to the heartbeats. That stays as it is;
only the stop handling is added, to the retry wait and the heartbeats.
- `run_nrf_lifecycle` takes a `std::stop_token`. Its NFRegister retry loop sleeps with
  `sbi_core::nrf::sleep_unless_stopped` and returns on a stop request; its heartbeats use
  the stop-aware `sbi_core::nrf::run_heartbeats(client, reg, interval, stop)`.
- `main()` holds the thread as a `std::jthread`, which asks it to stop and joins it when `main()`
  returns, before the exit handlers run.
- No library change: `libs/sbi-core` already has both functions (ADR-0757).

**Disclosed.**
- *Shutdown can wait for one NRF request*, as in ADR-0757: a request in flight is not cancelled, and
  the join waits for it, bounded by the client timeouts (connect 5 s, total 30 s by default).
- *The original race is not forced by a test*, as in ADR-0757. The test differs from the other NFs'
  because there is no probe loop: with no NRF the thread only waits 5 s between retries, too close
  to any bound to tell a stop-aware wait from one that is not. The new test
  `TsctsfShutdown.SigtermExitsPromptlyWhileTheNrfLifecycleThreadWaitsBetweenHeartbeats` therefore
  starts an NRF, lets the TSCTSF register, so the thread waits 15 s for its first heartbeat, sends
  SIGTERM and requires a normal exit with status 0 within 5 s (scaled, ADR-0617). It passes on main
  too, where the thread is detached; it fails if the heartbeats do not end on the stop request. It
  guards the new join, not the crash.
- *A regression would hang the test, not only fail it.* With heartbeats that ignore the stop request
  the test fails at its deadline, but the TSCTSF never exits and the test harness's SIGTERM-and-wait
  teardown (`spawn_guard.hpp`) then waits for it with no bound of its own. Measured below: the run
  ended only when the TSCTSF was killed by hand.
- *Every NF took about 1.1 s from SIGTERM to exit in this Debug `--coverage` build* (TSCTSF on main
  and on this branch, GMLC; three runs each), so a first attempt with a 2 s bound failed on main as
  well. The bound is 5 s, as for the other NFs.
- *No NFDeregister on SIGTERM.* The TSCTSF sends none, so the NRF keeps the instance until its heartbeat
  expires. Unchanged here.
- *9 NFs still detach the thread* once this merges. This is the last NF of the third agreed batch (ADRF, DCCF, GMLC, LMF, TSCTSF).

**Rejected alternatives.**
- *All remaining NFs in one PR.* Against one subsystem per PR (CLAUDE.md working style), as in ADR-0757.
- *Exit with `_exit` / `std::quick_exit` after the io_context stops, or cancel the in-flight
  request.* Rejected in ADR-0757 for the reasons given there; nothing about the TSCTSF changes them.

**Verified.** Measured locally on 2026-12-13, in a Debug `--coverage` build of this branch
(targets `tsctsf`, `nrf`, `integration_tests`):
- `ctest -R Tsctsf`: 9 of 9 passed, the new test among them (4.23 s).
- The new test against main's `nfs/tsctsf/src/main.cpp` (detached thread): passed (4.29 s).
- The new test with this branch but `run_heartbeats` called without the stop token (the
  `[[noreturn]]` overload): failed at its deadline; the run took 540.93 s, until the hung TSCTSF was
  killed by hand.
- Syntax-only compile of `nfs/tsctsf/src/main.cpp`: the same 2 warnings as on main, none new.
