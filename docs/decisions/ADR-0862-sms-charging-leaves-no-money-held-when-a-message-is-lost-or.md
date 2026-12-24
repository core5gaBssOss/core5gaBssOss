## ADR-0862: SMS charging leaves no money held when a message is lost or an NF dies

**Date:** 2026-12-23. **Status:** Proposed.

**Context.** The SMSF kept SMS outcomes in memory and dropped them after five attempts; a lost answer to an
Initial left its reservation at the CHF for good (ADR-0848). The CHF ended a session before it settled it, and
only logged a balance system that did not answer. In each case the customer's money stayed held. Gap BSS-04 of
ADR-0860.

**Decision:**

1. **SMSF, outcomes.** With `sms_charging.spool_dir` each SMS is on disk before the CHF is asked. An outcome is
   repeated with the same idempotency key until the CHF takes it, also after a restart: `report_attempts` times
   every `retry_interval_ms`, then every `retry_later_ms`. One SMSF per directory.
2. **SMSF, lost Initial.** It is repeated with its key, the CHF answers as the first time (TS 29.500 clause
   5.2.8), and the session is released as not delivered. The sender was told that the SMS failed.
3. **SMSF died before the outcome.** Released as not delivered: not charged, since nobody can say it arrived.
4. **CHF, settlement.** What a session does to the balance is written to Valkey before it is tried, and repeated
   every `settlement_retry_seconds` until the balance system has answered. This holds for N40, Gy, Ro, CAP and SMS.
   The session ends after that, and a Release that fails halfway can be repeated.
5. **CHF, lost reservation.** When the balance does not answer a reservation, the CHF makes it again with the same
   key to learn the result, and gives it back.
6. **CHF, no outcome at all.** An SMS session without an outcome for `sms_session_timeout_seconds` (3600) is ended:
   nothing charged, one Release CDR.
7. **Balance management** takes an `idempotency-key` header on `reserveBalance` and `adjustBalance`: a repeated
   request gets the first answer, with `x-idempotent-replay: true`, and moves no money. Keys are kept 7 days.
   Neither header is in TMF654; without them nothing changes.
8. When the balance system does not say which bucket a subscriber uses, the CHF no longer guesses their own.

**Not done (disclosed).**

- A CHF killed in the moment between the balance's answer to a reservation and its own note of it leaves that
  reservation held. No session counts it; it shows as a `reserve_balance` row with no counterpart.
- A CHF killed between writing the Release CDR and ending the session writes that CDR again when the Release is
  repeated. The money moves once.
- IEC: when the answer is lost, the SMS may have been charged and the sender told that it failed. TS 32.274 has no
  refund for it.
- An SMS delivered while the CHF is unreachable for longer than `sms_session_timeout_seconds` is not charged.
- A refused debit (the balance fell below it) is logged, not repeated.
- `spool_dir` is empty in `config/smsf.json`, for an SMSF started by hand: it warns, and keeps outcomes in memory.
  Compose and Helm set it. The files are not forced to disk one by one: a host that loses power can lose the last.
- The cost under load is not measured. The Helm templates were not rendered: no `helm` here.

**Upgrade.** Apply `deploy/db/charging/71-balance-idempotency.sql` (`scripts/db/migrate.py`) before the new balance
management starts; without the table it answers every settlement with an error.

**Verified (2026-12-23).** `SmsCharging` with the real nrf, smsf and chf, and a scripted balance that keeps the
ledger; each test ends on nothing held and the right amount paid once: a lost Initial answer; the CHF and then the
SMSF killed (SIGKILL) with an outcome open; the SMSF killed before the outcome; the SMSF gone for good; the balance
away and the CHF killed with the settlement open; the balance's answers lost for the settlement and for the
reservation. With the CHF and
SMSF from before this change the first five fail with money still held. The last two (the balance's lost answers) fail
there too, but prove nothing about it: the script loses only answers to requests with a key, and that CHF sends none.
`BalanceLossless.ARequestWithTheSameIdempotencyKeyMovesMoneyOnce` on PostgreSQL, with 8 requests at once. The other
charging suites (79 tests) and `release_cdr_amount_tests` (3) pass. Not tested: the scripted balance and the real one
in the same run, and a CHF killed on Gy or CAP.

**Rejected alternatives.** One new "settle" call at the balance management: not in TMF654, and the two existing calls
are enough once they can be repeated. Reading the open reservations from the balance's database at start: the CHF
would need another service's tables. Charging an SMS whose outcome is unknown: a customer could pay for an SMS that
never arrived.

**Update 2026-12-25: gap BSS-04 is closed.** `scripts/test/sms-charging-in-containers.sh`, with the real CHF, balance
management, PostgreSQL, Valkey and Doris: 200 SMS from ten subscribers, 8 to 12 answers lost, the CHF and the balance management
killed ten times by turns. Seven runs of seven: the 150 delivered SMS paid once each (7.50 EUR), the 50 others nothing, no money
held, 200 Release records and none twice. The requests come from a script that repeats them as the SMSF does; the SMSF's own part
is what `SmsCharging` tests. The two short moments named above under "Not done" remain; no run hit one of them.
