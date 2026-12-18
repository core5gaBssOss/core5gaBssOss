## ADR-0781: The MFAF stops and joins its NRF lifecycle thread before it exits

**Date:** 2026-12-13. **Status:** Accepted (maintainer-approved follow-up of ADR-0757, 2026-12-13: one NF per PR).

**Context.** ADR-0757 found that a detached NRF lifecycle thread can still be inside OpenSSL when
`main()` returns after SIGTERM and the exit handlers clean OpenSSL up; the UDR crashed that way in
the v0.3.2 ASan run. It disclosed that 24 other NFs start the same thread with
`std::thread(run_nrf_lifecycle, ...).detach()`. The NSSF, BSF, 5G-EIR, AUSF, PCF, UDM, NSACF, SMSF, NEF, UDSF, ADRF, DCCF, GMLC, LMF and TSCTSF followed in ADR-0764..0778, and the AANF in ADR-0780 (open PRs). The MFAF is the next
(`nfs/mfaf/src/main.cpp`). No MFAF crash has been observed; the pattern is the same.

**Decision:** The MFAF takes ADR-0757's pattern unchanged.
- `run_nrf_lifecycle` takes a `std::stop_token`. Its NRF probe loop and its NFRegister retry loop
  sleep with `sbi_core::nrf::sleep_unless_stopped` and return on a stop request; its heartbeats use
  the stop-aware `sbi_core::nrf::run_heartbeats(client, reg, interval, stop)`.
- `main()` holds the thread as a `std::jthread`, which asks it to stop and joins it when `main()`
  returns, before the exit handlers run.
- No library change: `libs/sbi-core` already has both functions (ADR-0757).
- Kept as it is: the MFAF's 4-argument `run_nrf_lifecycle` with its configurable `heartbeat_seconds`
  (heartbeats every `heartbeat_seconds / 2`). The MFAF's other thread, `delivery`, was already joined
  at the end of `main()` after the shutdown watcher stops its consumer; unchanged.

**Disclosed.**
- *Shutdown can wait for one NRF request*, as in ADR-0757: a request in flight is not cancelled, and
  the join waits for it, bounded by the client timeouts (connect 5 s, total 30 s by default).
- *The original race is not forced by a test*, as in ADR-0757. The new test
  `MfafShutdown.SigtermExitsPromptlyWhileTheNrfLifecycleThreadIsStillProbing` starts the MFAF with no
  NRF, so the thread is in its probe loop (about 30 s), sends SIGTERM and requires a normal exit with
  status 0 within 5 s (scaled for sanitizer builds, ADR-0617). It passes on main too, where the
  thread is detached; it fails if the thread is joined without ending on the stop request. It guards
  the new join, not the crash.
- *No NFDeregister on SIGTERM.* The MFAF sends none, so the NRF keeps the instance until its heartbeat
  expires. Unchanged here.
- *6 NFs still detach the thread* once this and ADR-0780 (AANF) merge: the NWDAF, SCP, UPF, AMF, CHF and SMF. The fourth agreed batch is AANF, MFAF and NWDAF; the SCP, UPF and AMF follow as the fifth.

**Rejected alternatives.**
- *All remaining NFs in one PR.* Against one subsystem per PR (CLAUDE.md working style), as in ADR-0757.
- *Exit with `_exit` / `std::quick_exit` after the io_context stops, or cancel the in-flight
  request.* Rejected in ADR-0757 for the reasons given there; nothing about the MFAF changes them.

**Verified.** Measured locally on 2026-12-13, in a Debug `--coverage` build of this branch
(targets `mfaf`, `nrf`, `integration_tests`), with the UDR's test PostgreSQL (127.0.0.1:5437) and a
Valkey (127.0.0.1:6379) running:
- `ctest -R Mfaf`: 10 of 10 passed, the new test among them (2.46 s).
- The new test against main's `nfs/mfaf/src/main.cpp` (detached thread): passed (2.42 s).
- The new test with this branch but the probe loop's sleep not stop-aware: failed (30.48 s for the
  run), the MFAF still running at the 5 s deadline.
- Syntax-only compile of `nfs/mfaf/src/main.cpp`: the same 3 warnings as on main, none new.

**Update (2026-12-18): the shutdown test is skipped under TSan.**

- **Report:** CI TSan, run 49193313708. The `MfafShutdown` test timed out at 50 s with "mfaf did
  not answer on 7800".
- **Cause:** not slow start-up. The mfaf stopped after creating its event bus producer and never
  listened. librdkafka's C11 `thrd_create` broker threads are invisible to TSan, which is why
  every other MFAF test already skips under TSan.
- **Fix:** the MFAF cannot run without its bus (`event_bus_brokers` is required), so the test now
  skips itself under TSan with the same detection as `test_mfaf.cpp`.
  - It is reported as skipped, not passed.
  - It still runs on the ASan and plain legs.
- **Verified** (local TSan build): `ctest -R MfafShutdown` was skipped in 3 of 3 runs.
