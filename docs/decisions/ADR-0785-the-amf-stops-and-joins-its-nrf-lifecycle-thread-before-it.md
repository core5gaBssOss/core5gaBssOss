## ADR-0785: The AMF stops and joins its NRF lifecycle thread before it exits

**Date:** 2026-12-13. **Status:** Accepted (maintainer-approved follow-up of ADR-0757, 2026-12-13: one NF per PR).

**Context.** ADR-0757 found that a detached NRF lifecycle thread can still be inside OpenSSL when
`main()` returns after SIGTERM and the exit handlers clean OpenSSL up; the UDR crashed that way in
the v0.3.2 ASan run. It disclosed that 24 other NFs start the same thread with
`std::thread(run_nrf_lifecycle, ...).detach()`. The NSSF, BSF, 5G-EIR, AUSF, PCF, UDM, NSACF, SMSF, NEF, UDSF, ADRF, DCCF, GMLC, LMF and TSCTSF followed in ADR-0764..0778, the AAnF, MFAF and NWDAF in ADR-0780..0782, and the SCP and UPF in ADR-0783..0784 (open PRs). The AMF is the next
(`nfs/amf/src/main.cpp`). No AMF crash has been observed; the pattern is the same.

**Decision:** The AMF takes ADR-0757's pattern unchanged.
- `run_nrf_lifecycle` takes a `std::stop_token`. Its NRF probe loop and its NFRegister retry loop
  sleep with `sbi_core::nrf::sleep_unless_stopped` and return on a stop request; its heartbeats use
  the stop-aware `sbi_core::nrf::run_heartbeats(client, reg, interval, stop)`.
- `main()` holds the thread as a `std::jthread`, which asks it to stop and joins it when `main()`
  returns, before the exit handlers run.
- No library change: `libs/sbi-core` already has both functions (ADR-0757).
- The new `std::jthread` sits where the detached call was, before `li_poi`, `event_notifier` and
  `ngap_thread`. `ngap_thread` is joined explicitly after `run_multi_threaded()` (ADR-0394); the
  lifecycle thread is stopped and joined later, when `main()` returns, after `event_notifier` and
  `li_poi` are destroyed. It uses none of them (its arguments are copies).

**Disclosed.**
- *Shutdown can wait for one NRF request*, as in ADR-0757: a request in flight is not cancelled, and
  the join waits for it, bounded by the client timeouts (connect 5 s, total 30 s by default).
- *The original race is not forced by a test*, as in ADR-0757. The new test
  `AmfShutdown.SigtermExitsPromptlyWhileTheNrfLifecycleThreadIsStillProbing` starts the AMF with no
  NRF, so the thread is in its probe loop (about 30 s), sends SIGTERM and requires a normal exit with
  status 0 within 5 s (scaled for sanitizer builds, ADR-0617). It passes on main too, where the
  thread is detached; it fails if the thread is joined without ending on the stop request. It guards
  the new join, not the crash.
- *The AMF's other threads were not examined for the exit-time race.* `paging_supervisor` (a
  `std::jthread`) and `ngap_thread` are joined. Not examined: the per-association threads that
  `run_ngap_lifecycle` starts (coordinated by `NgapShutdownCoordinator`, ADR-0394), the LI IRI-POI's
  own threads (`amf::LiPoi`, when `li_poi.enabled`, which does TLS towards the MDF2), and the
  `EventExposureNotifier`'s worker. Any of them could still be inside OpenSSL at exit; this ADR does
  not claim otherwise.
- *No NFDeregister on SIGTERM.* The AMF sends none, so the NRF keeps the instance until its heartbeat
  expires. Unchanged here.
- *7 NFs still detach the thread* once this merges. This is the last NF of the fifth agreed batch (SCP, UPF, AMF); the CHF and SMF follow with their other threads.

**Rejected alternatives.**
- *All remaining NFs in one PR.* Against one subsystem per PR (CLAUDE.md working style), as in ADR-0757.
- *Exit with `_exit` / `std::quick_exit` after the io_context stops, or cancel the in-flight
  request.* Rejected in ADR-0757 for the reasons given there; nothing about the AMF changes them.

**Verified.** Measured locally on 2026-12-13, in a Debug `--coverage` build of this branch
(targets `amf`, `nrf`, `integration_tests`), with the UDR's test PostgreSQL (127.0.0.1:5437) and a
Valkey (127.0.0.1:6379) running:
- `ctest -R Amf`: 111 of 112 passed, the new test among them (2.40 s). The one failure,
  `NwdafUeMobility.CollectedAmfLocationReportsBecomeTimeSlotsForTheSupi`, starts an NWDAF, which
  exits at startup without its Doris feature store; the local Doris was started two minutes after
  that test ran. Not an AMF test of this change.
- The new test against main's `nfs/amf/src/main.cpp` (detached thread): passed (2.45 s).
- The new test with this branch but the probe loop's sleep not stop-aware: failed (33.24 s for the
  run), the AMF still running at the 5 s deadline.
- Syntax-only compile of `nfs/amf/src/main.cpp`: the same 4 warnings as on main, none new.
