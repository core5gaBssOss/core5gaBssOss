## ADR-0773: The UDSF stops and joins its NRF lifecycle thread before it exits

**Date:** 2026-12-13. **Status:** Accepted (maintainer-approved follow-up of ADR-0757, 2026-12-13: one NF per PR).

**Context.** ADR-0757 found that a detached NRF lifecycle thread can still be inside OpenSSL when
`main()` returns after SIGTERM and the exit handlers clean OpenSSL up; the UDR crashed that way in
the v0.3.2 ASan run. It disclosed that 24 other NFs start the same thread with
`std::thread(run_nrf_lifecycle, ...).detach()`. The NSSF, BSF, 5G-EIR, AUSF, PCF, UDM, NSACF, SMSF and NEF followed in ADR-0764..0772 (open PRs). The UDSF is the next
(`nfs/udsf/src/main.cpp`). No UDSF crash has been observed; the pattern is the same.

**Decision:** The UDSF takes ADR-0757's pattern. Its `run_nrf_lifecycle` differs from the UDR's in
shape (six parameters, a configurable heartbeat, a profile with `udsfInfo` and `nfServices`, its
own retry log line); all of that stays as it is, and only the stop handling is added.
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
  `UdsfShutdown.SigtermExitsPromptlyWhileTheNrfLifecycleThreadIsStillProbing` starts the UDSF with no
  NRF, so the thread is in its probe loop (about 30 s), sends SIGTERM and requires a normal exit with
  status 0 within 5 s (scaled for sanitizer builds, ADR-0617). It passes on main too, where the
  thread is detached; it fails if the thread is joined without ending on the stop request. It guards
  the new join, not the crash.
- *No NFDeregister on SIGTERM.* The UDSF sends none, so the NRF keeps the instance until its heartbeat
  expires. Unchanged here.
- *14 NFs still detach the thread* once this merges. This is the last NF of the second agreed batch (UDM, NSACF, SMSF, NEF, UDSF).

- *The heartbeat is configurable, unchanged.* The UDSF passes its configured `heartbeat_seconds`
  to the NRF as `heartBeatTimer` and heartbeats every `heartbeat_seconds / 2`; a stop request ends
  the wait between heartbeats whatever its length.
- *Shutdown order.* `main()` joins its worker thread explicitly after `run_multi_threaded()` returns
  (the worker is stopped by `on_shutdown_signal`). The lifecycle `jthread` is then stopped and
  joined at the return. Both are joined before the exit handlers run.
- *Observation, not changed here:* the UDSF's NFRegister PUT carries no `3gpp-Sbi-Sender-Timestamp`
  header, which the other NFs send. TS 29.500 V19.7.0 lists that header under "Optional to support
  custom headers" (clause 5.2.3.3, Table 5.2.3.3-1; defined in 5.2.3.3.2), and clause 6.11.2.2 says
  a client "may include" it, so leaving it out is conformant; it is only inconsistent with the
  other NFs.

**Rejected alternatives.**
- *All remaining NFs in one PR.* Against one subsystem per PR (CLAUDE.md working style), as in ADR-0757.
- *Exit with `_exit` / `std::quick_exit` after the io_context stops, or cancel the in-flight
  request.* Rejected in ADR-0757 for the reasons given there; nothing about the UDSF changes them.

**Verified.** Measured locally on 2026-12-13, in a Debug `--coverage` build of this branch
(targets `udsf`, `nrf`, `udsf_integration_tests`), with the UDR's test PostgreSQL (127.0.0.1:5437) and a
Valkey (127.0.0.1:6379) running:
- `ctest -R Udsf`: 19 of 19 passed, the new test among them (2.17 s).
- The new test against main's `nfs/udsf/src/main.cpp` (detached thread): passed (2.20 s).
- The new test with this branch but the probe loop's sleep not stop-aware: failed (30.33 s for the
  run), the UDSF still running at the 5 s deadline.
- Syntax-only compile of `nfs/udsf/src/main.cpp`: the same 3 warnings as on main, none new.
