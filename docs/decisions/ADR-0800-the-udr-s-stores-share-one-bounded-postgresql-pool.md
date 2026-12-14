## ADR-0800: The UDR's stores share one bounded PostgreSQL pool

**Date:** 2026-12-14. **Status:** accepted (maintainer approved the start-up-flake fixes, 2026-12-13).

**Context.** Every UDR store class in `nfs/udr/src/stores.hpp` owned its own `pqxx::connection`
and a mutex: 83 store classes, plus the expiry sweeper's connection, so the UDR opened 84 PostgreSQL
connections one after the other before it listened. CI keeps failing one or two integration tests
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
- Connections at start: pool size + 1 (9 by default) instead of 84.
- When all leases are in use, a request waits up to 5 s (PgPool's bound) and then answers 503
  through sbi-core's handler boundary (ADR-0449). Before, a store's requests queued on its mutex
  without a bound. Concurrency across stores is capped at the pool size, where it was 83; disclosed
  as a tuning point, not measured under the 100K-subscriber load yet.
- Unchanged: like the per-store connections before it, PgPool does not reconnect a broken
  connection.

**Verified.** See the PR body for the measured numbers (start-up time before and after, the new
`UdrDbPool.StoresShareABoundedPoolAndConcurrentReadsAllAnswer` test, and the Udr* and
UdmSdmGapClosure* subsets).

**Rejected alternatives.**
- *Open the per-store connections lazily.* Faster start-up, but the UDR would still hold up to 84
  connections once warm, and the first request to each store would pay the connect.
- *Drop the per-store mutexes.* More concurrency, but it changes the ordering of read-modify-write
  operations (lost updates under READ COMMITTED); it would need `SELECT ... FOR UPDATE` per store
  and its own review.
- *Raise PostgreSQL's max_connections.* Treats the symptom; start-up still opens 84 connections.
