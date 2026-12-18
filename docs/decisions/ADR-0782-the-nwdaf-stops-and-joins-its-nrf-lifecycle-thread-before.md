## ADR-0782: The NWDAF stops and joins its NRF lifecycle thread before it exits

**Date:** 2026-12-13. **Status:** Accepted (maintainer-approved follow-up of ADR-0757, 2026-12-13: one NF per PR).

**Context.** ADR-0757 found that a detached NRF lifecycle thread can still be inside OpenSSL when
`main()` returns after SIGTERM and the exit handlers clean OpenSSL up; the UDR crashed that way in
the v0.3.2 ASan run. It disclosed that 24 other NFs start the same thread with
`std::thread(run_nrf_lifecycle, ...).detach()`. The NSSF, BSF, 5G-EIR, AUSF, PCF, UDM, NSACF, SMSF, NEF, UDSF, ADRF, DCCF, GMLC, LMF and TSCTSF followed in ADR-0764..0778, and the AAnF and MFAF in ADR-0780..0781 (open PRs). The NWDAF is the next
(`nfs/nwdaf/src/main.cpp`). No NWDAF crash has been observed; the pattern is the same.

**Decision:** The NWDAF takes ADR-0757's pattern unchanged.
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
  `NwdafShutdown.SigtermExitsPromptlyWhileTheNrfLifecycleThreadIsStillProbing` starts the NWDAF with no
  NRF, so the thread is in its probe loop (about 30 s), sends SIGTERM and requires a normal exit with
  status 0 within 5 s (scaled for sanitizer builds, ADR-0617). It passes on main too, where the
  thread is detached; it fails if the thread is joined without ending on the stop request. It guards
  the new join, not the crash.
- *No NFDeregister on SIGTERM.* The NWDAF sends none, so the NRF keeps the instance until its heartbeat
  expires. Unchanged here.
- *7 NFs still detach the thread* once this merges. The SCP, UPF and AMF follow in ADR-0783..0785; the CHF and SMF with their other threads (ADR-0786, ADR-0788).

**Rejected alternatives.**
- *All remaining NFs in one PR.* Against one subsystem per PR (CLAUDE.md working style), as in ADR-0757.
- *Exit with `_exit` / `std::quick_exit` after the io_context stops, or cancel the in-flight
  request.* Rejected in ADR-0757 for the reasons given there; nothing about the NWDAF changes them.

**Verified.** Measured locally on 2026-12-13, in a Debug `--coverage` build of this branch
(targets `nwdaf`, `nrf`, `integration_tests`), with the UDR's test PostgreSQL (127.0.0.1:5437), a
Valkey (127.0.0.1:6379) and a local Apache Doris (`all-in-one-4.1.3`, the NWDAF feature store
`nfs/chf/schema.features.doris.sql` applied; the NWDAF exits at startup without it) running:
- `ctest -R Nwdaf`: 117 of 118 passed, the new test among them (2.42 s). The one failure,
  `NwdafOamCollect.CollectsFromTheRealSimulatorIntoTheOamPmTimeline`, connects to Valkey on the CI
  port 16379 unless `NWDAF_REDIS_URL` says otherwise; rerun with
  `NWDAF_REDIS_URL=tcp://127.0.0.1:6379`, `ctest -R NwdafOamCollect` passed 4 of 4. It does not
  start the NWDAF process, so it is unaffected by this change.
- The new test against main's `nfs/nwdaf/src/main.cpp` (detached thread): passed (2.48 s).
- The new test with this branch but the probe loop's sleep not stop-aware: failed (30.56 s for the
  run), the NWDAF still running at the 5 s deadline.
- The new test after rebuilding this branch: passed (2.47 s).
- Syntax-only compile of `nfs/nwdaf/src/main.cpp`: the same 7 warnings as on main, none new (the test file shows
  3 more, all in shared test headers and present on main).

**Update (2026-12-18): redis++ reply-parsing static, after a TSan report in train 3.**

- **Report:** CI TSan, run 49193313708, test `NwdafShutdown`. A data race in redis++
  `reply::parse(ParseTag<void>)` (reply.cpp:154) between the QOS_MON and OAM collection setup
  threads.
- **Cause:** no redis++ object or connection is shared wrongly. Both threads use the pooled
  `sw::redis::Redis` from `connect_redis_or_die`, which is thread-safe. The racing object is
  redis++'s only dynamically initialised function-local static (`static const std::string OK`,
  reply.cpp:150), which both threads touched on first use.
  - That initialisation is thread-safe in C++.
  - redis++ is built by vcpkg without `-fsanitize=thread`, so TSan cannot see its guard, while
    the `std::string` accesses resolve to instrumented code in the NF binary.
- **Fix** (libs/nf-config, separate commit): `connect_redis_or_die` and its cluster variant parse
  one locally built "OK" status reply on the connecting thread, before any NF thread starts.
  - No command is sent, so nothing changes on the wire.
  - It applies to every NF that connects through these helpers.
- **Rejected: a `.tsan-suppressions` rule on `reply::parse`.** It would also hide real races in
  that function.
- **Verified** (local TSan build): `ctest -R NwdafShutdown` passed in 3 of 3 runs with no TSan
  report; Valkey, and Doris with `chf_features`, ran in containers.
  - **Limit:** the race needs two threads to make their first such reply at the same moment. It
    was not reproduced locally before the fix (no pre-fix rebuild), so the clean runs are weaker
    evidence than a before/after pair.
