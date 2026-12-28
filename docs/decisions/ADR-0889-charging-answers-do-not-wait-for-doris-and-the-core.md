## ADR-0889: Charging answers do not wait for Doris, and the core measured against free5GC v4.3.0

**Date:** 2026-12-25. **Status:** Proposed.

**Context.** Gap PERF-01 of ADR-0860 asks for a comparison with free5GC v4.3.0, with raw results. Its first look showed that
100 phones that ask for a session at once waited 6.2 to 6.6 s at our core. The CHF sent each CDR to Doris by itself
(`cdr_batch_size` 1), one connection for all, about 50 ms each, inside the charging request. Since ADR-0861 the CDR is in the
journal on disk before that, so the wait gained nothing.

**Decision:**

1. `cdr_batch_size` 0, the new default, is automatic: 500 with a journal (`cdr_journal_dir`), 1 without. The CHF's own thread
   sends the batches, at the latest after `cdr_flush_interval_ms` (1000). Both keys are in `config/chf.json` and on the CHF's
   screen in the operator GUI.
2. The query that a bill or a TAP batch reads from sends the waiting CDRs first, so it does not miss the last second.
3. The rules of the comparison were written before any time was read (`docs/BENCHMARK_METHOD.md`), the scripts are in
   `scripts/benchmark/free5gc`, and all runs, the first look included, are in `docs/results/free5gc-v4.3.0`.
4. Our fork of the simulator got two fixes, for both systems: phones that hear a cell at the same time use it at the same
   time, and the gNB's table of phones has a lock. Without the lock the gNB crashed in about one of three runs.
5. The SMF uses an `invocationSequenceNumber` again when the request with it never reached a CHF. Before, each usage report
   given up during an outage left a hole in the numbers, and the CHF raised its alarm for a lost record that never was. If a
   CHF may have had the request, the number stays used. The SBI client no longer says "could not connect" when an instance took
   the request first and died later.

**Result (2026-12-25, medians of three runs, 100 phones at once; times in ms).**

| | all registered | per phone, median | per phone, 95 % | all sessions up |
|---|---|---|---|---|
| ours (TLS with client certificates and OAuth2) | 230 | 179 | 206 | 296 |
| free5GC, `http` and OAuth2 | 655 | 528 | 595 | not measured |
| free5GC, `https` without OAuth2 | 603 | 431 | 479 | not measured |

Memory of the programs after the registrations: ours 350 MiB, free5GC 243 and 196 MiB. Ours also needs Doris, about 2.5 to
3 GiB; free5GC's MongoDB has about 100 MiB. So ours is faster and larger.

**Not done (disclosed).**

- free5GC's sessions and the speed of data (cases 2 to 4) wait for its kernel module on the test machine. `traffic.sh` is
  written and was not run. PERF-01 stays open until then.
- **Data used above the granted volume is not billed.** While no CHF answers, the phones' traffic goes on. In the test below
  they used 170.5 MB and paid for 160. The records show the full volume. This was so before; whether to bill it is open.
- One machine, 100 phones, one slice. Nothing here says how either system does with 100,000.
- A host that loses power can lose about the last second of CDRs, as ADR-0861 says. Before this change a CDR was in Doris when
  the charging answer left. `cdr_batch_size` 1 brings that back.
- The new keys were not tried in a browser.

**Verified (2026-12-25).** `CdrDorisOutage.WithAJournalNoChargingAnswerWaitsForDoris` passes with a real Doris and fails without
the change (2.0 s against 0.17 s for 20 CDRs). The 18 CDR tests pass. With phones: `billing`, `restarts`, `lifecycle` and
`failover` (CHF killed, and stopped for 12 s) pass; the octets charged equal those of the UPF. The failover test now waits for
its reports in the place of 6 s: with the change they come in step, and it counted just before the second ones.

Gap BSS-03 of ADR-0860: `scripts/test/journal-in-containers.sh`, 16 phones with traffic, Doris killed, 80 usage reports charged
without it, the CHF killed, both started again. The 128 records that only the journal had went to Doris. In the end 208 records,
208 different ones, none missing in the numbering, octets equal to the UPF's, no money held, no alarm. The first run, before
point 5, had 60 numbers missing. `ChargingSessions.ANumberThatNoChfGotIsUsedAgain` and
`Alternatives.AnInstanceThatDiesLaterMayHaveHadTheRequest` pass.

**Rejected alternatives.** Batches without a journal: a killed CHF would lose CDRs. More connections to Doris: it is not made for
single rows, and each charging answer would still wait. Leaving the first look out of the results: it is what found this.

**Update 2026-12-25 (ADR-0891).** Data above the granted volume no longer passes, so there is none to bill.

**Update 2026-12-28: the comparison is complete, PERF-01 is closed.** Sessions and data of free5GC v4.3.0 were measured with the core of v0.4.0,
and all of our cases again. Medians: 100 phones registered in 249 ms (free5GC 704 with `http`, 497 with `https`), with a session each in 315
ms (508, 487). One phone gets 2122 Mbit/s of TCP down (1848, 1836). free5GC is better in processor time per gigabyte (23 s against 37), in
memory (243 to 278 MiB against 480 for the programs, 90 against 2958 for the databases) and, with `https`, in the median time of one session
(192 ms against 206). Its SMF crashed in 7 runs. It ran without quota and without the transfer of CDR files, because neither could be
measured. All figures: `docs/BENCHMARK_RESULTS.md`. Still not done: more than 100 phones, and any figure of free5GC with online charging.
