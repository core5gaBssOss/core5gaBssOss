## ADR-0815: Product catalog, subscriber management and roaming interconnect serve their SBI on the worker pool

**Date:** 2026-12-19. **Status:** Proposed.

**Context.** ADR-0808 moved balance management from a bare `ioc.run()` to
`sbi_core::run_multi_threaded` after the v0.3.3 qualification calibration showed every CHF reserve
queueing on its one serving thread. It left three BSS services on one thread and said so: product
catalog (TMF620), subscriber management (TMF632 and the internal account and subscriber API) and
roaming interconnect (TMF651). Provisioning already used the worker pool. The qualification run
did not point at these three; this change makes the BSS services consistent with the NFs
(ADR-0239/0670) before a load profile does.

**Decision:** the `main()` of product catalog, subscriber management and roaming interconnect
calls `sbi_core::run_multi_threaded(ioc)` in place of `ioc.run()`. The thread count is
`SBI_WORKER_THREADS`, else one per core (ADR-0670). No route, body, status code or configuration
key changes. The product-catalog change ships in its own pull request, because the repository's
one-area rule (`.github/labeler.yml`) gives `bss/product-catalog` its own area.

Why running the handlers in parallel is safe in each:

- **Product catalog:** each of its three stores leases a PostgreSQL connection per call from its
  mutex-guarded `nf_config::PgPool` (`db_pool_size`, 16 in `config/product-catalog.json`); the
  stores hold no other mutable state (base URL and pool).
- **Subscriber management and roaming interconnect:** each store holds one `pqxx::connection`
  and a `std::mutex`, and every store method that touches the connection takes the lock first
  (checked method by method in `store.cpp`: 14 lock sites in subscriber management, 5 in roaming
  interconnect, no unlocked use). Database calls therefore stay one at a time per store; what runs
  in parallel is TLS, HTTP/2 framing and JSON parsing and serialisation.
- In all three, `main()` keeps no mutable state shared between handlers besides the
  OpenTelemetry counters (thread-safe) and the `sbi_core` rate limiter (mutex-guarded), and
  `libs/tmf-core` has no mutable statics or shared random generators.
- The HTTP/2 server has been safe to drive from several threads since ADR-0239
  (`SbiCoreConcurrencyIntegration`).

Disclosed:

- **No test runs any of the three binaries on several threads**, and no test fails without this
  change: their routes are registered inline in `main()` and no test spawns them. The evidence is
  the review above, the sanitizer builds in CI and the server-level concurrency test. The same
  gap is open for balance management (ADR-0808).
- **No throughput gain is measured or claimed.** In subscriber management and roaming
  interconnect the single connection per store still serialises database work, so the gain there
  is bounded to the non-database part of a request; a connection pool for them is not part of
  this change.
- On a host with more cores than `db_pool_size`, product-catalog handlers beyond 16 wait for a
  connection (5 s acquire timeout); timeouts show in `product_catalog_db_pool_exhaustion_total`.
- The v0.3.3 qualification run keeps build 8c6da321 unchanged (user decision, 2026-12-19: main
  run at 250 UEs on v0.3.3); this change ships after v0.3.3.

**Rejected alternatives.**

- **Leave them on one thread until a measurement points at them:** ADR-0808 showed what a single
  serving thread does under load, and the qualification profile does not call these services
  enough to show it; waiting means finding the same limit later under a different load.
- **Give subscriber management and roaming interconnect a `PgPool` in the same change:** a
  store rewrite with its own review; the worker pool alone is safe with the locked connection.
- **One ADR per service:** the change and its safety argument are the same shape in all three.

**Verified** (2026-12-19): the three changed `main.cpp` files compile (`-fsyntax-only` against the
main checkout's compile database) and are clang-format-18 clean. CI runs the build, the
`ProductCatalog*`, `SubscriberManagementPostgresTest`, `SubscriberLifecycle`, `RoamingLossless`
and `RoamingInterconnectPostgresTest` tests and the sanitizers. No ctest total is quoted, because
none was measured locally.
