## ADR-1020: Load runs follow each other without a person

**Date:** 2026-12-30. **Status:** Accepted (user, 2026-12-30: each run cleans up and starts the next one, without approvals).

**Context.** On the test machine each step of a run was a command of its own, and many of them asked for an approval. A run that ended at night waited until the morning, and its data stayed.

**Decision:** `scripts/e2e-voice/run_queue.py` takes a list of runs and does their steps: traffic, checks, evidence, cleaning, next run. The list is read and approved once. A run is cleaned only when all its checks passed and its evidence is copied with SHA-256. Otherwise the queue stops, tells it and keeps everything. A check that counts faults must give one number within its limit: no answer is a failure. Each run has its own compose project and named volumes, and only those are removed.

**Rejected.**

- One database for all runs, cleaned with `DELETE`: runs share day partitions and balances, and the vacuum afterwards disturbs the next run.
- To go on after a failed run: the next run would need the space, and the data that explains the fault would go.
- To let the assistant decide each step: that is what asked for the approvals.

**Limits.**

- What a clean step deletes is in the list of the machine. The queue cannot see whether that is more than the run's own data.
- A step that ran during a reboot stops the queue, unless it has `repeat`.
- Commands that need the administrator are not possible.
- Not yet used on the test machine.

**Verified.** `scripts/e2e-voice/test_run_queue.py`, 9 tests, in CI.
