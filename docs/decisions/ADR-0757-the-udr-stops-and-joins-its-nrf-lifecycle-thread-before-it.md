## ADR-0757: The UDR stops and joins its NRF lifecycle thread before it exits

**Date:** 2026-12-12. **Status:** Accepted (maintainer-approved follow-up to the v0.3.2 release, 2026-12-12).

**Context.** The ASan job of the v0.3.2 version bump (#166, run 48845521419, attempt 1) failed
`UdmUeauGapClosureIntegration.GenerateGbaAvProducesRealN3GAkaVector`. Besides the test's own race
(fixed separately in `test_udm_ueau_gap_closure_214.cpp`, ADR-0383 update), the log showed the UDR
crashing at teardown: after "signal 15 received", AddressSanitizer reported a SEGV in
`pthread_rwlock_rdlock`, called from OpenSSL's `ERR_error_string_n` through libcurl's
`ossl_connect_step2`, from `sbi_core::http2::Client::send` in `run_nrf_lifecycle`
(`nfs/udr/src/main.cpp`). The UDR started that thread with `std::thread(...).detach()`. When
`main()` returned after SIGTERM, the process's exit handlers cleaned up OpenSSL (its global error
lock among it) while the detached thread was still in a TLS handshake with the NRF, and the thread
read the freed lock.

**Decision.**
- `libs/sbi-core` gains a stop-aware `run_heartbeats(client, reg, interval, stop)` that returns once
  `stop` is requested (a heartbeat already in flight completes first), and
  `sleep_unless_stopped(stop, duration)`, an interruptible sleep. The `[[noreturn]]`
  `run_heartbeats` stays for every other NF.
- The UDR's `run_nrf_lifecycle` takes a `std::stop_token`. Its NRF probe loop, its NFRegister retry
  loop and its heartbeats all end on a stop request.
- `main()` holds the thread as a `std::jthread`. When `main()` returns, the `jthread` asks it to stop
  and joins it before the exit handlers run, so no thread is inside OpenSSL while they clean it up.

**Disclosed.**
- *Shutdown can wait for one NRF request.* A request already in flight is not cancelled: the join
  waits for it, bounded by the client's timeouts (connect 5 s, total 30 s by default,
  `SBI_CLIENT_CONNECT_TIMEOUT_MS` / `SBI_CLIENT_TIMEOUT_MS`). With the NRF answering, this is
  milliseconds.
- *The same pattern is in 24 other NFs.* `std::thread(run_nrf_lifecycle, ...).detach()` appears in
  25 `nfs/*/src/main.cpp` files on main. Only the UDR crash was observed. The others can move to the
  same `jthread` + stop-aware `run_heartbeats`, one NF per PR, if the maintainer wants it.
- *The original race is not forced by a test.* It needs the thread to be inside OpenSSL at the
  moment the exit handlers run. The new tests check the mechanism instead: a stop request ends
  `run_heartbeats` within its wait, and `sleep_unless_stopped` reports a stop. Every ASan run that
  SIGTERMs a UDR exercises the join.

**Rejected alternatives.**
- *End the process with `std::quick_exit` / `_exit` after the io_context stops.* That skips the exit
  handlers the NFs rely on to flush buffered state on the way out ("stopping every io_context, so
  buffered state is flushed on the way out"), and it would change every NF's shutdown at once.
- *Fix all 25 NFs in this PR.* It goes against one subsystem per PR (CLAUDE.md working style).
  The library part is shared, so each later NF change is small.
- *Interrupt the in-flight curl request on stop.* `sbi_core::http2::Client` has no cancellation
  hook. Adding one is a larger change to a library every NF uses, for a wait that is bounded anyway.

**Verified.** A syntax-only compile of `libs/sbi-core/src/nrf_heartbeat.cpp`,
`tests/integration/test_nrf_heartbeat.cpp` and `nfs/udr/src/main.cpp` (no errors, no new
warnings). The new tests `NrfHeartbeat.AStopRequestEndsTheHeartbeatLoopWithinItsWait` and
`NrfHeartbeatSleep.SleepUnlessStoppedReportsWhetherTheWholeDurationPassed` run in CI. They were not
run locally: this host's runner build trees are cleaned after each job, and a local build takes
about 2 hours.
