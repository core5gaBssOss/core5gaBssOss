## ADR-0808: Balance management serves its SBI on the worker pool, not one thread

**Date:** 2026-12-18. **Status:** Proposed.

**Context.** `bss/balance-management` ended `main()` with a bare `ioc.run()`, so its whole
TMF654 SBI ran on one thread. ADR-0239 moved the NFs to `sbi_core::run_multi_threaded` (sized by
ADR-0670), but balance management, product catalog, subscriber management and roaming
interconnect were not moved; provisioning was. The CHF calls `POST /reserveBalance` on every
grant, so every grant in the system queued behind that one thread.

The v0.3.3 qualification run on the test machine (build 8c6da321, the 30M CDR / 1M customer run,
15-minute calibration windows, measured 2026-12-18 by the session driving that machine) showed it:
5,436 CDR/min (90.6 CDR/s) at 250 UEs, then 4,363 CDR/min (72.7 CDR/s) at 350 UEs, with 0
reserve failures and 0 SMF-to-CHF timeouts at both levels. More load gave less throughput: as the
simulator took more CPU, the single serving thread got less of it. The v0.3.2 run reached about
9,700 CDR/min on a comparable mix. How much of that gap this change closes is not measured yet.

**Decision:** balance management's `main()` calls `sbi_core::run_multi_threaded(ioc)` in place
of `ioc.run()`, as the NFs do. The thread count is `SBI_WORKER_THREADS`, else one per core
(ADR-0670). Nothing else changes: no route, body, status code or configuration key.

Why running the handlers in parallel is safe here:

- Each handler leases its own PostgreSQL connection from the store's `nf_config::PgPool`
  (mutex and condition variable; `db_pool_size` connections, 16 in `config/balance-management.json`).
- A reserve or unreserve is one conditional `UPDATE ... WHERE remaining_value_amount >= $1` (or
  `reserved_value_amount >= $1`) in its own transaction, so two parallel reserves cannot both
  spend the same balance. `BalanceLossless.ParallelReservesNeverOverdraw` already drives 32
  reserves of 5 against a bucket of 100 from 16 threads and expects exactly 20 to succeed.
- `BalanceStore` holds no other mutable state (its members are the base URL and the pool). The
  rate limiter is mutex-guarded and the OpenTelemetry counters are thread-safe.
- The HTTP/2 server has been safe to drive from several threads since ADR-0239
  (`SbiCoreConcurrencyIntegration`).

Disclosed:

- **No test exercises the balance-management binary itself on several threads.** Its routes are
  registered inline in `main()` and no test spawns the binary, so no test fails without this
  change. The evidence is the two tests above (the store under 16 threads, the server on the
  worker pool) plus a later qualification measurement. A spawned-binary test is a follow-up.
- On a host with more cores than `db_pool_size`, handlers beyond 16 wait for a connection (the
  `PgPool` acquire timeout is 5 s); the waits that time out show in
  `balance_management_db_pool_exhaustion_total` (ADR-0450). Pool size is not tuned here.
- Product catalog, subscriber management and roaming interconnect still serve on one thread. Out
  of scope for this change; the qualification run did not point at them.
- The running v0.3.3 qualification run keeps build 8c6da321 unchanged (user decision,
  2026-12-18); this change ships after v0.3.3.

**Rejected alternatives.**

- **Keep one thread and add CHF-side concurrency:** the CHF already serves grants on its worker
  pool, so its reserves already arrive in parallel; they queue at balance management, and more
  CHF threads add queueing, not throughput.
- **Run several balance-management replicas behind one service name:** works, but needs Compose
  and Helm changes for a limit the shared worker pool removes inside one process.
- **Move all four single-threaded BSS services at once:** wider than the measured bottleneck; each
  needs its own check of shared state first.

**Verified** (2026-12-18): the changed `bss/balance-management/src/main.cpp` compiles
(`-fsyntax-only` against the main checkout's compile database) and is clang-format-18 clean. CI
runs the build, `BalanceLossless.*` and the sanitizers. No ctest total is quoted, because none
was measured locally.

**Update (2026-12-19), the spawned-binary test.** The first disclosure above ("no test exercises
the balance-management binary itself on several threads") is closed by
`tests/integration/test_balance_management_worker_pool.cpp`. It starts the real binary with
`SBI_WORKER_THREADS=4` against the charging DB and drives `POST /reserveBalance` over HTTP/2 + mTLS:

- `BalanceManagementWorkerPool.ParallelReservesOnOneBucketAreAllAnsweredAndNoneIsLost`: 32 reserves
  of 5 against a bucket of 100, from 16 threads at once. All 32 are answered 201, exactly 20
  complete and 12 fail, and the bucket ends at 0 remaining and 100 reserved. It guards
  correctness only; it passes on one thread too.
- `BalanceManagementWorkerPool.AReserveWaitingOnItsBucketDoesNotHoldUpAnotherBucket`: the test
  holds bucket A's row lock, sends a reserve on A, and waits until PostgreSQL shows that UPDATE
  blocked by the lock (`pg_blocking_pids`). A reserve on bucket B must then be answered 201
  within 5 s while A still waits; A completes once the lock is released.

`SBI_WORKER_THREADS` cannot select one thread (ADR-0670 clamps it to at least 2), so the
one-thread case was checked by building `main()` with `ioc.run()` in place of
`run_multi_threaded`. On that build the second test fails: B is not answered (status 0) while A
waits. The first test still passes. Not covered: throughput; the gain is still unmeasured here.

**Verified** (2026-12-19), on a local Debug `--coverage` build against a fresh `postgres-chf`
container with `deploy/db/charging/` applied: `--gtest_filter='BalanceManagementWorkerPool.*:BalanceLossless.*'`
passed 9/9 twice; with the one-thread mutation, the second test failed and the first passed. No
ctest total was run.
**Measured** (2026-12-19, mastermindAI, 24 cores, while CI jobs ran on the same host): balance
management alone, `POST /reserveBalance` over mTLS from `tools/sbi-loadgen`, closed loop, 32
clients (one bucket each) x 4 outstanding requests, 5 s warm-up, 30 s windows, three interleaved
rounds per binary, PostgreSQL 16 in Docker with the `deploy/db/charging` balance DDL. Build
7d73eec7~1 (one thread): 813, 802, 791 req/s, p50 157 ms, p99 198 ms. Build 7d73eec7 (worker
pool): 5,791, 5,811, 5,869 req/s, p50 22 ms, p99 35 ms. Every response was 201 and there were no
transport errors. Afterwards, 715,354 reserves of 0.01 matched exactly the reserved and the
consumed totals (7,153.54 each). This is the service in isolation, not the end-to-end CDR rate;
the v0.3.3 qualification run keeps 8c6da321 and does not include this change.
