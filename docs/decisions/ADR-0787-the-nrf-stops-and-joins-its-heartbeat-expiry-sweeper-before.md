## ADR-0787: The NRF stops and joins its heartbeat-expiry sweeper before it exits; the sweep interval is configuration

**Date:** 2026-12-13. **Status:** Accepted (maintainer-approved 2026-12-13, including the new
configuration key; follow-up of ADR-0757).

**Context.** The NRF runs a heartbeat-expiry sweeper: every 5 s it deregisters NF instances whose
heartbeat (TS 29.510, NF heart-beat) has lapsed and sends NF_DEREGISTERED status notifications to
their subscribers. On main it is a detached `std::thread` looping `while (true) { sleep_for(5 s);
sweep(); }` (`nfs/nrf/src/main.cpp:458`). Detached, it can be inside OpenSSL (a notification over
TLS) when the exit handlers clean OpenSSL up -- the race ADR-0757 found in the UDR -- and it is never
stopped. The 5 s period was a constant.

**Decision:**
- The sweeper is a `std::jthread heartbeat_sweeper` that `main()` stops and joins when it returns.
  Its loop is `while (sbi_core::nrf::sleep_unless_stopped(stop, interval)) sweep();`, so the wait
  ends at once on the stop request.
- Within a sweep, `stop_requested()` is checked before each expired NF's notifications. A sweep that
  is running finishes the NF whose NF_DEREGISTERED notifications are being sent, then stops.
- The interval is configuration (guardrail 8): `heartbeat_sweep_interval_seconds` in
  `config/nrf.json`, default 5 (the value it always had), overridable by
  `NRF_HEARTBEAT_SWEEP_INTERVAL_SECONDS`, minimum 1. The derived files are regenerated:
  `deploy/docker/lab/config/nrf.json` (`tools/lab/gen_compose_config.py`),
  `deploy/helm/nrf/files/nrf.json` (`tools/lab/gen_helm_config.py`) and
  `gui/web/src/schemas/nf-config/nrf.schema.json` (`gui/schema-gen/derive_nf_config_schemas.py`); all
  three `--check` runs pass.
- New test `NrfShutdown.SigtermExitsPromptlyWhileTheHeartbeatSweeperWaits`
  (`tests/integration/test_nrf_shutdown.cpp`, in `integration_tests`): starts the NRF with the
  interval set to 60 s by the environment variable, waits for port 7777 and 1 s more, sends SIGTERM
  and requires a normal exit with status 0 within 5 s (scaled, ADR-0617).

**Disclosed.**
- *Stop behaviour of a sweep in progress.* The expired NFs after the current one in that sweep are
  removed from the registry without their NF_DEREGISTERED notifications being sent, as they would
  have been when the detached thread was cut off at exit. Subscribers learn of them only from the
  NRF's absence. This is not new loss, but it is now a defined point rather than wherever exit cut
  the thread.
- *The new test does not fail on main.* On main the sweeper is detached, so the NRF does not wait
  for it and exits promptly (the race is in what the detached thread may be doing during exit, which
  this test cannot provoke reliably). The test guards against the joined thread's wait not being
  stop-aware; that variant fails (below).
- *No NFDeregister/notification flush on SIGTERM* beyond the above; unchanged.

**Rejected alternatives.**
- *Keep the thread detached.* Leaves the OpenSSL-at-exit race of ADR-0757.
- *Join without a stop-aware wait.* Shutdown would wait up to one interval (5 s by default, 60 s in
  the test).
- *Keep the interval a constant.* A business/operational setting that needs a recompile to change
  (guardrail 8); the maintainer approved the key with its derived files regenerated.

**Verified.** Measured locally on 2026-12-13 in a Debug `--coverage` build of this branch, with the
UDR's test PostgreSQL and a Valkey running:
- `ctest -R Nrf`: 68 of 68 passed, the new test among them (2.25 s).
- The new test against main's `nfs/nrf/src/main.cpp` (detached sweeper): passed (2.25 s), as
  explained above.
- The new test with this branch but the sweeper's wait a plain `sleep_for`: failed (60.51 s), the
  NRF still running at the 5 s deadline.
- The new test after rebuilding this branch: passed (2.26 s).
- Syntax-only compile of `nfs/nrf/src/main.cpp`: the same 3 warnings as on main, none new.
