## ADR-0885: Charging records become usage features, a model and a policy: the NWDAF judges a subscriber's usage and the PCF acts on it

**Date:** 2026-12-24. **Status:** Accepted. Closes gap ADV-01 of ADR-0860. Extends ADR-0350, ADR-0358, ADR-0369 and ADR-0370.

**Context.** The NWDAF reported ABNORMAL_BEHAVIOUR (TS 23.288 6.7.5) from a daily table that somebody had to fill by hand,
with statistics of the day, and nobody asked for it: the PCF never called the NWDAF (N23). The daily table was also wrong.
It added up the volumes of the charging records, but in the default `usage_reporting_mode` an Update carries a running
total. A long session counted many times, and a session without Updates counted nothing.

**Decision.** One chain, from the charging record to the policy. How to run it:
[`docs/operations/usage-analytics.md`](../operations/usage-analytics.md).

- **Usage per window.** `nfs/chf/usage_extract.sql` makes what each subscriber used per DNN and window (300 s) from the CHF's
  records, in both reporting modes: running totals become differences, and a session with its Release is scaled to the total
  that the Release carries (ADR-0853). The daily table is computed with the same expressions.
- **The NWDAF runs it itself**, every 60 s, one replica at a time, the last 15 minutes again each time for records that come
  late, and the whole history after a start without one. When Doris refuses for lack of memory, the subscribers are done in
  2, 4, 8 ... parts.
- **A model of the subscriber's own usage.** The amount of a window is a level from 0 to 100 on a logarithmic scale. That is a
  forecast like the one of NF_LOAD, with the same trainer, model store, ONNX runtime and accuracy monitoring. The MTLF trains
  on the charging records only, never on made-up data, and its data set names no subscriber.
- **The better model stays.** The newest fifth of the data is kept out of the training. The new model and the one in use are
  both judged on it; a new one that is right less often is not provided.
- **Judgement.** UNEXPECTED_LARGE_RATE_FLOW when a subscriber uses `abnormal_ratio` (5) times what the model expects; the
  Exception Level is that ratio, the confidence is the model's accuracy, the lower of training and use. Below
  `accuracy_threshold` (70 %), or without a model, the statistics of the day are used as before.
- **The PCF decides, by the operator's table.** It subscribes with Nnwdaf_EventsSubscription for any UE on the DNNs of its
  `analytics_actions` (TS 23.503 6.1.1.3). A row says which exception, from which level and confidence on, limits the session
  AMBR to what, and for how long after the last report. The lower of this limit and a spending limit (N28) holds. The limit ends
  by itself, so a lost NWDAF leaves every session with its own policy.
- **The default only logs.** The row in `config/pcf.json` has no `maxSessionAmbr`; an operator who wants the limit adds it.

Two older defects came out: an ABNORMAL_BEHAVIOUR subscription ignored its `dnns`, and an AnLF refused to monitor the accuracy
of any model but NF_LOAD.

**Rejected alternatives.**

- One threshold for everybody: a heavy user would always be reported, a light one never.
- Kafka between CHF and NWDAF: the records are in Doris already, with what survived a crash (ADR-0861); a second way would have
  to agree with it.
- Usage from the UPF through the SMF (Nsmf_EventExposure): one subscription per subscriber, and other numbers than the bill has.
- The model sets the speed: the model informs, the deterministic table decides (CLAUDE.md guardrail 7).
- One extraction query for everything: it ran out of memory with 3 million records and a 2.4 GB Doris.

**Not done (disclosed).**

- The usage is as recent as the SMF's reports. With a large quota a session reports late, and the burst is seen only then.
- A burst raises the subscriber's own expected value for the next four windows, so a long one is reported at its start only.
  `holdSeconds` has to cover the rest.
- Two counters of one rating group that run at the same time cannot be told apart in the records: up to about 10 % too much
  while the session is open. After its Release the total is right.
- A subscriber who suddenly uses nothing counts against the accuracy. Many sessions that end at once can put the model out of
  use for a while; then the statistics apply.
- The statistics keep reporting a subscriber until midnight, and need a day before to compare with.
- Only UNEXPECTED_LARGE_RATE_FLOW uses the model; TOO_FREQUENT_SERVICE_ACCESS stays statistics, the other seven exceptions are
  not built. The PCF uses no other analytics and looks up no NWDAF at the NRF: `nwdaf_base_url` is a setting.
- The PCF keeps its limits in memory. After a restart they are gone until the next report.
- `nfs/chf/training/train_quota_sizing.py` (CHF quota sizing, off by default) still reads the running totals as amounts.
- The trainer was tried with usage that follows a pattern. How good the model is for real customers is not known.
- Measured with 3 million records, not with the 30 million of the large run.

**Verified.** `scripts/test/analytics-in-containers.sh`, with UERANSIM's phone and the real NFs: the CHF's records of the
phone's own traffic (and 20 written histories to learn from) give a model that is right in 99 % of the held-out windows; a
burst of 31 Mbit/s is reported at level 10; the PCF limits the session to 4 Mbit/s and the phone gets 3.8. The NWDAF is then
killed, the limit ends after its 15 s, and the phone has 60 Mbit/s again. No subscriber with usual usage is reported.

`tests/integration/test_nwdaf_usage_pipeline.cpp` does the same with real NRF, ADRF, both NWDAF roles, PCF and Doris, checks
that the usage is the last running total to the octet, and that a worse model does not replace the one in use.
`tests/conformance/test_nwdaf_usage_model.cpp` (8 tests) and `test_pcf_analytics.cpp` (8 tests).

With 3 million records of 100,000 subscribers on one machine: the whole history in 9 s, each refresh in about 3 s, the read for
judging all of them in 1.1 s; the sum of the usage equals the records exactly.

**Update 2026-12-25 (found by CI, #303).** Two defects:

- `subscriber_features` had no partitions for the days before it was created. With charging records older than that, no
  usage feature was computed, for up to `history_days`. The table now goes back 30 days, like `subscriber_usage`. The schema
  file also changes a table of an earlier release; Doris adds the partitions in its next cycle (10 minutes by default).
- The NWDAF took every refusal of Doris for a lack of memory and went up to 256 parts, and did not look at a stop in between.
  It now divides only for `MEM_LIMIT_EXCEEDED` or `MEM_ALLOC_FAILED`, and stops after the query that is running. One long
  query still delays the stop.

`history_days` above 30 is refused by both tables (disclosed). Verified: the new test
`NwdafUsagePipeline.ADayWithoutPartitionIsNoLackOfMemoryAndDoesNotDelayTheStop` fails with the old NWDAF and passes now; the
change of an existing table was tried on a local Doris (4 partitions before, 34 after).

**Update 2026-12-29 (known limits, not changed).**

- Training starts when enough windows are counted, whoever they belong to. When no subscriber has a history long enough to learn
  from, the data set is empty (`"series": {}`), the attempt fails and is logged as an error, and it is made again after 10 % more
  windows or at the next start. No model is replaced by such an attempt.
- The CHF learns of usage when the SMF reports it, so the use of a whole grant is in one 5-minute window of the features, also
  when the phone needed longer for it.
- A second training, on usage collected after the first model, has not been tried with real records.
