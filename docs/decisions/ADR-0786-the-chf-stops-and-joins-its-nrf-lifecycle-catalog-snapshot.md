## ADR-0786: The CHF stops and joins its NRF lifecycle, catalog snapshot refresh and CDR retention threads before it exits

**Date:** 2026-12-13. **Status:** Accepted (maintainer-approved 2026-12-13: the lifecycle as in
ADR-0757, plus the catalog refresh and the retention sweep where the same pattern applies, keeping
the ADR-0353 shutdown order).

**Context.** ADR-0757 found that a detached NRF lifecycle thread can still be inside OpenSSL when
`main()` returns after SIGTERM and the exit handlers clean OpenSSL up; the UDR crashed that way in
the v0.3.2 ASan run. The CHF (`nfs/chf/src/main.cpp`) starts three detached threads that never end:
- the NRF lifecycle, `std::thread(run_nrf_lifecycle, ...).detach()`, as the other NFs;
- the catalog snapshot refresh (ADR-0446, `run_catalog_snapshot_refresh`), which fetches the
  product catalog with its own mTLS `sbi_core::http2::Client` every `catalog_snapshot_refresh_interval_seconds` (30 in
  `config/chf.json`) and so can be inside OpenSSL at exit like the lifecycle;
- the CDR retention sweep (when `cdr_retention_days > 0`), which sleeps an hour and then calls
  `cdr_writer.apply_retention(...)` on a reference to `main()`'s `cdr_writer`; detached, it could
  wake during teardown and call into a destroyed `cdr_writer`.
No CHF crash from these has been observed.

**Decision:**
- *NRF lifecycle:* as in ADR-0757. `run_nrf_lifecycle` takes a `std::stop_token`; the probe and
  registration-retry sleeps are `sbi_core::nrf::sleep_unless_stopped`; heartbeats use the stop-aware
  `run_heartbeats` overload; `std::jthread nrf_lifecycle(...)`.
- *Catalog snapshot refresh:* `run_catalog_snapshot_refresh` takes a `std::stop_token`, loops
  `while (!stop.stop_requested())`, and its wait between refreshes is `sleep_unless_stopped`; it runs
  on `std::jthread catalog_snapshot_refresh(...)`, declared after `catalog_snapshot`. A refresh in
  flight completes.
- *CDR retention:* `std::jthread cdr_retention`, declared immediately after `cdr_writer` and assigned
  in the `cdr_retention_days > 0` branch, loops
  `while (sleep_unless_stopped(stop, 1 h)) cdr_writer.apply_retention(...)`. Declared after
  `cdr_writer`, it is stopped and joined before `cdr_writer` is destroyed. A sweep in flight completes.
- *ADR-0353 order kept.* The explicit `cdr_writer.flush()` after `run_multi_threaded()` is unchanged
  and still runs before any destructor. The three threads are stopped and joined by their
  `std::jthread` destructors when `main()` returns, after the flush, in reverse declaration order.
- New tests (`tests/integration/test_chf_shutdown.cpp`, in `integration_tests`, with
  `CHF_CONFIG_TEMPLATE` added to its definitions). Each starts the real CHF with no NRF and a copy of
  `config/chf.json` whose CDRs go to an event bus with an unreachable broker (no Doris needed; the
  TSan leg's empty `CHF_CDR_EVENT_BUS_BROKERS` selects direct insert instead), waits for port 7784,
  sends SIGTERM and requires exit status 0 within 5 s (scaled, ADR-0617):
  - `ChfShutdown.SigtermExitsPromptlyWhileTheNrfProbeAndTheCatalogRefreshWait`: the NRF probe loop
    and the catalog refresh are both waiting;
  - `ChfShutdown.SigtermExitsPromptlyWhileTheCdrRetentionSweepWaits`: also with
    `cdr_retention_days` 1, so the retention thread is waiting its hour.

**Disclosed.**
- *A retention sweep can still overlap the ADR-0353 flush*, as on main: the threads are stopped only
  when `main()` returns, after the flush, to keep that order. Whether `apply_retention` and `flush`
  are safe to run concurrently was not examined here; this change does not make it more likely.
- *The new tests pass on main too.* On main the threads are detached, so the CHF does not wait for
  them; the races are in what they may do during exit, which a test cannot provoke reliably. The
  tests guard the joins: each variant with one wait not stop-aware fails (below).
- *The tests need the CHF's rating PostgreSQL (127.0.0.1:5434) and Valkey*, like the other CHF
  integration tests; CI has both. The first local run here, without the rating database, failed at
  startup for every CHF test and is not counted.
- *No NFDeregister on SIGTERM*, unchanged.

**Rejected alternatives.**
- *Stop the retention thread before the flush.* Changes the ADR-0353 order the maintainer asked to
  keep; it can be a follow-up if `apply_retention`/`flush` concurrency turns out to matter.
- *Keep the catalog refresh or retention thread detached.* Leaves the OpenSSL-at-exit race and, for
  retention, a possible call into a destroyed `cdr_writer`.
- *Exit with `_exit` / `std::quick_exit`.* Rejected in ADR-0757; nothing about the CHF changes that.

**Verified.** Measured locally on 2026-12-13 in a Debug `--coverage` build of this branch (targets
`chf`, `nrf`, `integration_tests`), with the UDR's test PostgreSQL, the CHF rating PostgreSQL
(127.0.0.1:5434) and a Valkey (127.0.0.1:6379) running:
- `ctest -R Chf`: 25 of 25 passed, the new tests among them (2.52 s and 2.36 s).
- The new tests against main's `nfs/chf/src/main.cpp` (detached threads): passed (2.58 s, 2.37 s).
- This branch with the NRF probe's sleep not stop-aware: both failed (30.65 s, 30.57 s).
- This branch with the catalog refresh's wait a plain `sleep_for`: both failed (30.62 s, 30.47 s);
  the refresh thread runs in both tests.
- This branch with the retention wait a plain `sleep_for(1 h)`: the catalog test passed (2.55 s)
  and the retention test hit ctest's 150 s timeout.
- The new tests after rebuilding this branch: passed (2.68 s, 2.37 s).
- Syntax-only compile of `nfs/chf/src/main.cpp`: the same 8 warnings as on main, none new.

**Update (2026-12-18): listeners close only after their accept thread is joined, after a TSan
report in train 3.**

- **Reports:** CI TSan, run 49193313708, two data races in the `ChfShutdown` tests:
  - boost::asio `reactive_socket_service_base` close against `accept`, in `DiameterServer`;
  - `ss7_core::SctpSocket::close_if_open` against `SctpSocket::accept`, in `CapServer`.
  In both, the destructor closed the listening socket while the accept thread was still inside
  `accept()`.
- **Fix:**
  - New `ss7_core::SctpSocket::wake()`, a separate commit in libs/ss7-core: `shutdown(2)` without
    closing and without writing `fd_`.
  - `CapServer` and `DiameterServer` now: `shutdown(2)` to wake the blocked accept, join the
    accept thread, then close.
- **Other users of `ss7_core::SctpSocket`:**
  - UDM `MapServer` has the same close-before-join pattern. It is fixed in its own PR.
  - The remaining users are client sockets in `nfs/udm/src/map_client.cpp` and in tests.
  - The AMF's NGAP listener uses the separate `ngap_core::SctpSocket`.
- **Verified** (local TSan build: Debug, `5GC_ENABLE_TSAN`, `setarch -R`, `ctest -j1`; Valkey,
  Doris with `chf_cdr`, and rating Postgres in containers; event bus empty as on CI's TSan leg):
  - before the fix (9d6791a7): `ctest -R ChfShutdown` failed 2/2 in 3 of 3 runs, with both
    reports (asio 6 times, SctpSocket 4 times);
  - after the fix: 2/2 passed in 3 of 3 runs, with no TSan report.
