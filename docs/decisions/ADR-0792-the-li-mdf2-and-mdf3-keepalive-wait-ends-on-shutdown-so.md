## ADR-0792: The LI MDF2 and MDF3 keepalive wait ends on shutdown, so SIGTERM is not held up for 10 s

**Date:** 2026-12-13. **Status:** Accepted (maintainer-approved 2026-12-13; li-mdf and li-mdf3 as one
subsystem, the LI mediation functions, in one change).

**Context.** The MDF2 (`nfs/li-mdf`) and MDF3 (`nfs/li-mdf3`) run the TS 103 221-1 clause 6.6.2
keepalive timers on a `keepalive_thread` that loops `while (running) { sleep_for(10 s); tick(); }`.
`main()` joins it after `run_multi_threaded()` returns, so after SIGTERM the process waited for the
rest of the current 10 s sleep before it could exit. With the integration tests' bounded teardown
(ADR-0779, open PR #193) this became a failure: in CI run 49101580397,
`LiMdf.ProvisionsOverX1AndDeliversAMediatedIriToTheLemf` failed with "spawned process ... did not
exit within 10000 ms of SIGTERM; it was SIGKILLed" (all 1,740 other tests passed). The two files
carry the same loop (`li-mdf/src/main.cpp:358-360`, `li-mdf3/src/main.cpp:352-354` on main).

A survey of every non-millisecond `sleep_for` in `nfs/`, `libs/` and `bss/` on main found no other
loop that sleeps 10 s or more without a way to stop it, beyond the CHF's catalog refresh and CDR
retention threads and the NRF's heartbeat-expiry sweeper, which are being changed separately
(follow-ups of ADR-0757). The UDSF's expiry worker sleeps `expiry_sweep_interval_ms` (250 ms by
default).

**Decision:** In both MDFs:
- The 10 s wait is a `std::condition_variable::wait_for(10 s, [] { return !running; })` instead of
  `sleep_for(10 s)`. When it returns because `running` is false, the loop ends without a further
  tick.
- `stop_keepalive()` clears `running` under the wait's mutex and notifies; it is called from the
  shutdown callback (`sbi_core::on_shutdown_signal`, which runs on an asio `signal_set` handler, not
  in a signal handler, so taking a mutex there is safe) and again before the join, as `running =
  false` was.
- While the process runs, the thread ticks every 10 s and calls `KeepaliveMonitor` exactly as
  before; the 10 s period and the actions (fault report, fault cleared, deactivate all tasks) are
  unchanged.
- New test binary `li_mdf_shutdown_tests` (`tests/integration/test_li_mdf_shutdown.cpp`):
  `LiMdfShutdown.Mdf2SigtermExitsPromptlyWhileTheKeepaliveThreadWaits` and
  `LiMdfShutdown.Mdf3SigtermExitsPromptlyWhileTheKeepaliveThreadWaits` start the real process, wait
  for its LI_X1 listener (opened after the keepalive thread starts and the shutdown handler is
  installed), wait 1 s, send SIGTERM and require a normal exit with status 0 within 5 s (scaled for
  sanitizer builds, ADR-0617). Like `test_li_mdf.cpp` they skip when Valkey (the warrant store) is not
  reachable, honouring `LI_MDF_REDIS_URL` / `LI_MDF3_REDIS_URL`.

**Disclosed.**
- *No final tick after the stop request.* The old loop, woken from its sleep after `running` was
  cleared, still ran one more `tick()` before it checked `running`, which could log a fault or even
  deactivate all tasks during shutdown. The new loop ends without it.
- *`sbi_core::nrf::sleep_unless_stopped` is not used.* The MDFs are deliberately not SBI NFs (they do
  not register with the NRF, `li-mdf/src/main.cpp` header), so a plain condition variable is used
  rather than a helper from the NRF namespace.
- *The ADMF (`nfs/li-admf`) is not changed.* Its `lifecycle.cpp` worker was not examined here; the
  sleep survey above found no long sleep in it.

**Rejected alternatives.**
- *Detach the keepalive thread.* It locks `monitor_mutex` and calls `store.deactivate_all()` on
  `main()`'s locals; detached, it could do so while they are destroyed.
- *A shorter sleep (e.g. 1 s with a counter).* Still delays SIGTERM and changes the timer code more
  than a wait that wakes on the stop request.
- *Split li-mdf and li-mdf3 into two PRs.* The loops are identical and the two are one subsystem; one
  change keeps them from diverging.

**Verified.** Measured locally on 2026-12-13 in a Debug `--coverage` build of this branch, with a
Valkey on 127.0.0.1:6379:
- `ctest -R "LiMdf|LiCcChain"`: 5 of 5 passed, among them both new tests (2.05 s and 2.06 s) and
  `LiMdf.ProvisionsOverX1AndDeliversAMediatedIriToTheLemf` (4.07 s).
- The new tests against main's `li-mdf` and `li-mdf3` (`sleep_for(10 s)`): both failed in each of 4
  runs, 10.08 s each; the processes were still running at the 5 s deadline and exited about 9 s after
  SIGTERM.
- The new tests on this branch, 4 more runs: both passed every time, 2.05-2.06 s (of which 1 s is the
  test's own wait before SIGTERM).
- Compiler warnings in `li-mdf/src/main.cpp` and `li-mdf3/src/main.cpp`: the same 2 as on main, none
  new; none in the new test.
