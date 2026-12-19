## ADR-0822: NFs exit at once instead of waiting for the metrics endpoint

**Date:** 2026-12-19. **Status:** Proposed.

**Context.** The user asked for faster CI. In the CI `build` job the Test step takes about 47 min of
a 51 to 78 min job; compiling takes 1 to 8 min, thanks to ccache. 1,819 tests run one after another,
and most that start NFs take 2, 4 or 6 s, almost exactly.

The cause: the Prometheus endpoint is served by civetweb, whose accept thread sees a stop request
only when its 2 s `poll()` returns. Every process therefore stayed up to 2 s after SIGTERM. Tests
stop their NFs one by one, so each NF added up to 2 s. Connecting to the metrics port during
shutdown cut an NRF's exit from 1,706 ms to 116 ms, which proved it.

**Decision.** `sbi_core::init_metrics` registers an exit handler. It starts a detached thread that
connects to the process's own metrics port every 10 ms until the listener is gone, for at most 5 s.
This ends the `poll()` at once. It applies to every NF and BSS service, and the endpoint itself is
unchanged.

**Verified.** Measured on one machine, Debug build:

| | Before | After |
|---|---|---|
| NRF, SIGTERM to exit | 1,706 ms | 15 to 17 ms |
| 18 HSS tests (9 start an NRF and an HSS) | 36.4 s | 1.5 s |

`MetricsFastExit.AnNfStopsWithoutWaitingForItsMetricsEndpoint` fails with an NRF built before the
change and passes with one built after it.

**Disclosed.**

- The effect on the whole CI run is measured by this change's own CI run, not claimed here.
- Only an IPv4 metrics address is handled, which is what every configuration uses. With a host name
  or IPv6 the exit is as slow as before.
- Lab and Kubernetes restarts are faster as well; that was not measured.

**Rejected alternatives.**

- *Rebuild civetweb with a shorter poll interval.* It needs a vcpkg overlay port and a rebuild of its
  dependents on every machine, and leaves the endpoint waking up more often for nothing.
- *Skip destruction with `_exit`.* Buffered CDRs, spans and logs are flushed on the way out.
- *Only split the tests over several jobs.* That hides the wait instead of removing it. It stays an
  option once the new test time is known.
