## ADR-0957: Valkey forgets an ended charging session after an hour

**Date:** 2026-12-28. **Status:** Accepted. Found in the v0.4.0 pilot, for v0.4.0.

**Context.** The CHF kept what Valkey has of a charging session (customer, balance, reserved money, last answers) after its end, on purpose, as an
audit trail. After the pilot hour 49,195 of these keys had no end; one takes 584 bytes. The 30M run opens about 11.8 million sessions, so by
calculation it would leave about 6.9 GB in Valkey, and an operator's CHF would grow for ever.

**Decision.** `ChargingDataStore::release()` gives the data of the ended session an hour to live, as its last step, so data of an active session never
goes away. The hour is longer when `idempotency_key_ttl_seconds` is longer, because a repeated request must find its earlier answer (ADR-0888).
The audit trail is the CDRs in Doris and the ledger of the balance, both of which stay.

**Not done (disclosed).** Sessions that ended before this version keep their keys. A session over `Nchf` that its client never ends stays as it was: it
has no supervision (ADR-0955). The memory of a long run was not measured yet; the 30M run reports it.

**Verified (2026-12-28).** `ChfCreditSession.ACallThatNobodyEndsIsClosedOnWhatItReportedAlsoAfterTheChfDied`: no end while the call is open,
an hour after it ended.

**Rejected alternatives.** Delete the data at once: a repeated last request would get "not found" and its client could not tell whether it was charged.
A setting for the hour: nobody needs another value, and one that is too short breaks repeated requests.
