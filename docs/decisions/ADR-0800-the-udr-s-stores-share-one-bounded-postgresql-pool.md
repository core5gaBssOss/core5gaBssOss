## ADR-0800: The UDR's stores share one bounded PostgreSQL pool

**Date:** 2026-12-14. **Status:** accepted (maintainer approved the start-up-flake fixes, 2026-12-13).

**Context.** Every UDR store class in `nfs/udr/src/stores.hpp` owned its own `pqxx::connection`
and a mutex: 83 store classes, some instantiated more than once (`KeyedJsonDocStore` per table),
plus the expiry sweeper's connection. Measured: the UDR held 89 PostgreSQL connections, all opened
one after the other before it listened. CI keeps failing one or two integration tests
with "udr never became reachable" under load (train #201 build attempt 1, #174 asan attempt 1); a
retry passes. ADR-0799 (PR #211) moved the tests' readiness waits onto the sanitizer-scaled
deadline; this is the second, separate fix: make the UDR's start-up itself cheaper. The project
already has a bounded pool, `nf_config::PgPool` (`libs/nf-config/include/nf_config/pg_pool.hpp`,
ADR-0445/0449), used by the LI ADMF and the CHF.

**Decision.**
- The UDR opens one `nf_config::PgPool` at start (fail-fast if PostgreSQL is unreachable, as
  before) and every store takes it by reference. Each store operation leases one connection for
  its transaction (`auto lease = pool_.acquire(); pqxx::work txn(lease.conn());`) and returns it
  when the transaction ends.
- Size from configuration: `db_pool_size` in `config/udr.json` (8), env `UDR_DB_POOL_SIZE`;
  optional with a default of 8 so an older config still starts. The compose, Helm and GUI-schema
  copies are regenerated.
- Each store keeps its mutex. Before, the mutex serialised a store's operations because they
  shared one connection; it now keeps exactly that ordering (read-modify-write operations such as
  `apply_patch` relied on it), so per-operation transaction semantics are unchanged. Different
  stores ran in parallel before and still do, now up to the pool size.
- The expiry sweeper keeps its own connection, as before: it runs on its own thread on a timer and
  must not compete with requests for a lease.

**Consequences.**
- Connections: pool size + 1 (9 by default) instead of 89 (measured, below).
- When all leases are in use, a request waits up to 5 s (PgPool's bound) and then answers 503
  through sbi-core's handler boundary (ADR-0449). Before, a store's requests queued on its mutex
  without a bound. Concurrency across stores is capped at the pool size, where it was 83; disclosed
  as a tuning point, not measured under the 100K-subscriber load yet.
- Unchanged: like the per-store connections before it, PgPool does not reconnect a broken
  connection.

**Measured** (2026-12-14, mastermindAI, Debug build, a fresh postgres:16-alpine with
`nfs/udr/schema.postgres.sql`, the NRF already running; a CI job was building on the same machine,
load ~10-16). Time from starting the udr process to its first HTTP answer (any status) on
`/nudr-dr/v2/subscription-data/nonexistent`, then the UDR's rows in `pg_stat_activity`, 3 runs each:

| | run 1 | run 2 | run 3 | connections |
|---|---|---|---|---|
| before (origin/main fc055512) | 1.877 s | 3.164 s | 2.608 s | 89 |
| after (this change, pool 8) | 0.601 s | 0.730 s | 1.335 s | 9 |

Three runs on a loaded machine: the direction is clear, the exact ratio is not a benchmark. The
binaries were linked against an HSS-branch build tree whose code generation renames two generated
types the UDR uses (`PpDataEntry`, `EeSubscription`); a local copy applied that rename for the
measurement only, nothing else differs.

**Verified** (same local build, same fresh database):
- `UdrDbPool.StoresShareABoundedPoolAndConcurrentReadsAllAnswer` (new): passes with this change
  (twice); against the origin/main UDR it fails with "the UDR holds 89 PostgreSQL connections"
  (expected <= 4).
- The Udr* suites plus `UdmSdmGapClosure228Integration` and `UdmSdmGapClosure236Integration`,
  linked into one local binary: 46 tests, 44 passed in one run; the 2 failures
  (`UdrNotFoundCauses.MissingDataIsDataNotFound`, `UdmSdmGapClosure236Integration.
  IdentifierLookupOpsReturnRealGpsiDataAndDiscloseReverseGap`) were the NRF failing to bind :7777
  ("Address already in use", the previous test's NRF still exiting) and both passed when run
  alone.
- Not run locally: the three `UdrOamProvisioningIntegration.Tmf640*` tests (they need the BSS
  provisioning PostgreSQL on 5434, not started here). The full ctest, the sanitizers and those
  tests are CI's (train).

**Rejected alternatives.**
- *Open the per-store connections lazily.* Faster start-up, but the UDR would still hold up to 84
  connections once warm, and the first request to each store would pay the connect.
- *Drop the per-store mutexes.* More concurrency, but it changes the ordering of read-modify-write
  operations (lost updates under READ COMMITTED); it would need `SELECT ... FOR UPDATE` per store
  and its own review.
- *Raise PostgreSQL's max_connections.* Treats the symptom; start-up still opens 84 connections.

**Update (2026-12-18), ADR-0807 finding 2 (user decision):** an exhausted connection pool now
answers **500** with cause SYSTEM_FAILURE, not 503. TS 29.500 table 5.2.7.2-1 gives SYSTEM_FAILURE
the status 500; its 503 causes (NF_CONGESTION, NF_SERVICE_CONGESTION) are for overload control,
which an exhausted pool is not. `PoolExhaustedError` is still caught on its own, so the pool's case
is logged as such. Where this ADR says the pool's exhaustion answers 503, read 500.
