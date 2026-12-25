## ADR-0668: No false CDR sequence gaps: CHF checks after flushing, SMF sends each session's Updates in order

**Date:** 2026-12-04. **Status:** Proposed.

**Context.** The 1-UE traffic run on mastermind-007 (2026-12-04, 08:52-08:54Z) produced 856
`Nchf_ConvergedCharging_Update` CDRs for one session. The CHF logged:

> CDR sequence gap detected for ChargingDataRef=chg-3 -- missing invocationSequenceNumber(s): 710

three times, and the same for 725 twice. Each Update carries an `invocationSequenceNumber`
(`ChargingDataRequest`, `TS32291_Nchf_ConvergedCharging.yaml`, type `Uint32`). The CHF checks that a
session's numbers are contiguous, because a hole means a charging record never reached the CDR
store. The point of the 10M-CDR run is to show that none are lost, so a false alarm here is as bad
as a missed one.

There were two causes, one in each NF.

1. **CHF: the gap check did not see unflushed rows.** `CdrWriter` batches rows (ADR-0338) and
   `detect_gaps` queried Doris only. A sequence number still in the batch was reported missing.
   The check also ran on every Update, reading the session's whole sequence history from Doris
   while holding the writer's lock. Every CDR write waited behind it, and the query grew with the
   session.
2. **SMF: a session's Updates raced each other.** Every Sx Session Report started its own detached
   thread. The `invocationSequenceNumber` was allocated on the PFCP thread, but the Updates were
   sent from those threads in whatever order they ran. So numbers could reach the CHF out of order.
   Also, an older Update's response could re-arm the URR after a newer one. That put back a volume
   threshold the session had already passed, and the UPF reported again almost at once.

**Decision.**

1. **CHF.** `CdrWriter::detect_gaps` flushes the pending batch before it queries Doris, under the
   same lock, so it sees every row this CHF has written. The per-Update gap check is removed. The
   Release check stays: the session is over, so its numbers must be contiguous, and it raises the
   existing P12 alarm (ADR-0282) and the `cdr_sequence_gap` counter.
2. **SMF.** Usage-report N40 work runs on `smf::ChargingUpdateQueue`
   (`nfs/smf/src/charging_update_queue.hpp`):
   - a ChargingDataRef always hashes to the same worker, and a worker runs its tasks one at a time
     in arrival order;
   - the `invocationSequenceNumber` is allocated inside the task, when the Update is sent, so the
     numbers follow send order;
   - the URR is re-armed from inside the same task, so re-arms happen in order;
   - different sessions run in parallel on `charging_update_workers` workers (config/smf.json,
     default 64, clamped to 1-1024).
   The Release path waits up to 5 s for the session's queued Updates (`wait_idle`) before sending
   the Release, so the Release carries the last number.

Disclosed limits:

- **Bounded queue.** Each worker holds at most `charging_update_queue_bound` queued reports
  (default 65,536). Beyond that a report is logged at error level and not sent to the CHF: that
  usage is then not charged, and the CHF will see a gap at Release. Both are resource limits, not
  3GPP values.
- **Throughput is at most workers / CHF latency.** Each worker waits for the CHF's answer before
  its next Update. The first version had 8 fixed workers; the mastermind-007 500-UE run
  (2026-12-04 20:02 IST) measured ~840 ms per Update inside an unbatched CHF (`cdr_batch_size` 1,
  one Doris INSERT per CDR), so the run was capped at ~8 CDR/s. The worker count is now
  configuration, default 64. The CHF latency itself is the larger lever: ADR-0338 batching.
- **Release does not wait forever.** If a session's Updates are still queued after 5 s, the Release
  goes anyway, with a warning. The late Updates then reach a released ChargingDataRef and get 404.
- **One session's Updates are serial.** A slow CHF response delays that session's next Update, and
  every session hashed to the same worker. This is the price of ordering.
- **Gaps across CHF instances.** The flush covers only this CHF's own batch. With several CHF
  instances writing one session (not the case in this lab), a row in another instance's batch can
  still look missing until it flushes.
- **The Update rate per MB is not addressed here.** The 1-UE run saw one Update per ~3.9 KB against
  a 10,000-octet grant. Out-of-order URR re-arms are a plausible cause, and this change removes
  them, but that is not yet measured.

**Rejected alternatives.**

- *Keep the per-Update check and just flush first.* It would stop the false alarms, but each Update
  would still flush a batch and run a growing Doris query under the writer's lock, defeating the
  batching ADR-0338 introduced for throughput.
- *Allocate the sequence number on the PFCP thread and reorder at the CHF.* The CHF cannot tell a
  late Update from a lost one without waiting, and the URR re-arm race in the SMF would remain.
- *One SMF thread for all charging work.* Ordered, but it serializes every session behind every
  other one; the load run needs thousands of sessions in parallel.
- *A mutex per ChargingDataRef held across the detached thread's HTTP call.* Threads waiting on the
  same mutex are not woken in arrival order, so ordering would not be guaranteed, and the
  thread-per-report count would still be unbounded.

**Verified** (2026-12-04, this branch):

- `CdrGapDetection.SeesUnflushedRowsAndStillReportsARealHole` in
  `tests/integration/test_cdr_retention.cpp` ran against a real Doris (apache/doris all-in-one,
  local). Rows 1, 2, 4 are flushed and 3 sits in the batch: no gap may be reported. Then 6 is
  written without 5: exactly `{5}` must be reported. It fails without the flush ("sequence 3 was
  written, only not yet flushed, and was reported missing") and passes with it.
- `SmfChargingUpdateQueue.*` (4 tests) in `tests/integration/test_smf_charging_update_queue.cpp`:
  one session's 200 tasks run in order and never concurrently; 64 sessions run in parallel;
  `wait_idle` waits for a session's queued work; the bound refuses the excess, and a throwing task
  does not stop its worker. Passed 5 runs in a row, plain and under ThreadSanitizer (no reports).
  The test exercises the queue alone; the old thread-per-report code had no unit to test, so it
  cannot be shown failing against it.
- `nfs/smf/src/main.cpp` and `nfs/chf/src/main.cpp` compile (syntax-only). The full build and
  ctest are CI's first run.
- Not yet verified: the absence of gap alarms on the mastermind-007 load run, and the Update rate
  per MB there. That is the real check.

**Addendum (2026-12-04, 23:10 IST): a failed Update no longer stops the session's charging.** The
mastermind-007 L2 run (500 UEs, batched CHF) found 238 of 448 traffic-sending sessions charged
only once. During the attach burst 241 Updates timed out ("could not reach CHF ... Timeout was
reached"). The task then returned without re-arming the URR. The UPF had already latched that
crossing, so it never reported again, and the session was never charged again.

Now:

- An Update with no answer is retried up to `charging_update_retries` times (config/smf.json,
  default 3), with backoff of 500 ms, 1 s and 2 s. Each retry carries the same
  `invocationSequenceNumber` and sets `retransmissionIndicator` (ChargingDataRequest,
  TS32291_Nchf_ConvergedCharging.yaml).
- If every attempt fails, the URR is re-armed one octet above the reported usage. The next packet
  then causes a new report, and the Update it triggers carries the usage since. The SMF grants no
  volume on the CHF's behalf.

Disclosed limits:

- **Retries block the worker.** Up to 3.5 s per failed Update. Other sessions hashed to that
  worker wait.
- **A retried Update can be charged twice.** If the CHF did process the first attempt and only the
  answer was lost, the retry writes a second CDR row with the same sequence number. The CHF does
  not deduplicate on `retransmissionIndicator`.
- **A sequence number can be used up.** When all attempts fail, that number is consumed, and the
  Release check reports it as a gap. That is a real signal: that Update never reached the CHF.
- **Not unit-tested.** Covered by syntax-only compilation and the next mastermind-007 run.

**Update 2026-12-25 (ADR-0891).** After an Update without an answer the URR is no longer armed again. The report is kept and sent
again, and the session has no new quota until a CHF answers.
