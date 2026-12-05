## ADR-0670: SBI_WORKER_THREADS sizes the SBI handler thread pool, default one per core

**Date:** 2026-12-04. **Status:** Proposed.

**Context.** `sbi_core::run_multi_threaded` (ADR-0239) drives every NF's SBI `io_context` with one
thread per core. Request handlers run on those threads and block on outbound SBI calls and database
writes. An NF whose handlers mostly wait therefore serves at most (threads / handler latency)
requests per second, with the CPU idle.

The mastermind-007 L2 load run (2026-12-04, 500 UEs, CHF CDR batching on) measured about 82
`Nchf_ConvergedCharging_Update`/s at 63% CPU. The SMF had 64 charging workers (ADR-0668), but the
CHF could only run one handler per core at a time.

**Decision.** `sbi_core::worker_thread_count()` decides the pool size:

- `SBI_WORKER_THREADS` if it is a positive decimal integer, clamped to 2..1024;
- otherwise the old default: `hardware_concurrency()`, at least 2.

A value that does not parse is logged and ignored. The variable applies to every NF built on
sbi-core, the same convention as `SBI_MAX_BODY_BYTES` and `SBI_MAX_TPS`.

Disclosed limits:

- **Environment, not config file.** `run_multi_threaded` takes no config, and this keeps one
  mechanism for all NFs. Helm and compose do not set it, so nothing changes unless an operator sets it.
- **More threads is not free.** Each thread has its own stack, and handlers that are CPU-bound
  gain nothing. The right value is measured per deployment, not derived.
- **Blocking handlers remain.** The real fix for waiting handlers is asynchronous outbound I/O.
  This only sizes the pool around it.

**Rejected alternatives.**

- *Raise the default (e.g. 4 × cores).* It changes every NF's behaviour without a measurement for
  each.
- *A per-NF JSON config key.* Each NF's main would need to pass it in; the run needed it for the
  CHF today, and the env var serves every NF the same way.

**Verified** (2026-12-04, this branch):

- `SbiWorkerThreads.EnvOverridesTheOnePerCoreDefaultAndIsClamped` (in
  `tests/integration/test_sbi_core_concurrency.cpp`) passes, built standalone against
  `io_context_pool.cpp`. It checks unset, empty, 96, 1 → 2, 100000 → 1024, and 0, -4 and 12abc →
  default.
- Not yet measured: the CHF's Update rate with `SBI_WORKER_THREADS=96` on mastermind-007.
