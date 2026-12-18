## ADR-0780: The AAnF stops and joins its NRF lifecycle thread before it exits

**Date:** 2026-12-13. **Status:** Accepted (maintainer-approved follow-up of ADR-0757, 2026-12-13: one NF per PR).

**Context.** ADR-0757 found that a detached NRF lifecycle thread can still be inside OpenSSL when
`main()` returns after SIGTERM and the exit handlers clean OpenSSL up; the UDR crashed that way in
the v0.3.2 ASan run. It disclosed that 24 other NFs start the same thread with
`std::thread(run_nrf_lifecycle, ...).detach()`. The NSSF, BSF, 5G-EIR, AUSF, PCF, UDM, NSACF, SMSF, NEF, UDSF, ADRF, DCCF, GMLC, LMF and TSCTSF followed in ADR-0764..0778 (open PRs). The AAnF is the next
(`nfs/aanf/src/main.cpp`). No AAnF crash has been observed; the pattern is the same.

**Decision:** The AAnF takes ADR-0757's pattern. Its `run_nrf_lifecycle` has no NRF probe loop
(like the TSCTSF's, ADR-0778); otherwise it has the UDR's shape.
- `run_nrf_lifecycle` takes a `std::stop_token`. Its NFRegister retry loop sleeps with
  `sbi_core::nrf::sleep_unless_stopped` and returns on a stop request; its heartbeats use the
  stop-aware `sbi_core::nrf::run_heartbeats(client, reg, interval, stop)`.
- `main()` holds the thread as a `std::jthread`, which asks it to stop and joins it when `main()`
  returns, before the exit handlers run.
- No library change: `libs/sbi-core` already has both functions (ADR-0757).

**Disclosed.**
- *Shutdown can wait for one NRF request*, as in ADR-0757: a request in flight is not cancelled, and
  the join waits for it, bounded by the client timeouts (connect 5 s, total 30 s by default).
- *The original race is not forced by a test*, as in ADR-0757. As for the TSCTSF (ADR-0778), with
  no probe loop and no NRF the thread only waits 5 s between retries, too close to any bound to tell
  a stop-aware wait from one that is not. The new test
  `AanfShutdown.SigtermExitsPromptlyWhileTheNrfLifecycleThreadWaitsBetweenHeartbeats` therefore
  starts an NRF, lets the AAnF register, so the thread waits 15 s for its first heartbeat, sends
  SIGTERM and requires a normal exit with status 0 within 5 s (scaled, ADR-0617). It passes on main
  too, where the thread is detached; it fails if the heartbeats do not end on the stop request. It
  guards the new join, not the crash. It is in `akma_e2e_integration_tests`, the target that builds
  with the AAnF's path (`AANF_PATH`), not in `integration_tests`.
- *A regression hangs this test until the suite's 120 s TIMEOUT* on this branch, because the test
  harness's teardown waits for the hung AAnF without a bound of its own. ADR-0779 (open PR) bounds
  that wait; with it, the same regression fails at the teardown bound instead.
- *No NFDeregister on SIGTERM.* The AAnF sends none, so the NRF keeps the instance until its heartbeat
  expires. Unchanged here.
- *7 NFs still detach the thread* once this merges. The fourth agreed batch is AAnF, MFAF and NWDAF; the SCP, UPF and AMF follow as the fifth.

**Rejected alternatives.**
- *All remaining NFs in one PR.* Against one subsystem per PR (CLAUDE.md working style), as in ADR-0757.
- *Exit with `_exit` / `std::quick_exit` after the io_context stops, or cancel the in-flight
  request.* Rejected in ADR-0757 for the reasons given there; nothing about the AAnF changes them.

**Verified.** Measured locally on 2026-12-13, in a Debug `--coverage` build of this branch
(targets `aanf`, `nrf`, `akma_e2e_integration_tests`), with the UDR's test PostgreSQL (127.0.0.1:5437) and a
Valkey (127.0.0.1:6379) running:
- `ctest -R Aanf|Akma`: 15 of 15 passed, the new test among them (4.10 s).
- The new test against main's `nfs/aanf/src/main.cpp` (detached thread): passed (4.08 s).
- The new test with this branch but `run_heartbeats` called without the stop token (the
  `[[noreturn]]` overload): failed; the AAnF was still running at the 5 s deadline, and the run ended
  at the suite's ctest TIMEOUT (`Timeout 120.11 sec`).
- Syntax-only compile of `nfs/aanf/src/main.cpp`: the same 1 warning as on main, none new.
