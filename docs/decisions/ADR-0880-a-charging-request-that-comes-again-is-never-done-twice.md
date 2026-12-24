## ADR-0880: A charging request that comes again is never done twice

**Date:** 2026-12-24. **Status:** Accepted. Amends ADR-0352 and ADR-0862.

**Context.** TS 29.500 5.2.8 lets a client mark a request with an idempotency key, so that the server knows a repeat. The CHF
let a repeat wait 2 seconds for the first one's answer and then did the request again. In the CI run of #298 the CHF needed
about 4 seconds for one reservation. The SMSF asked again, and the CHF held the money of one SMS three more times: 0.15 stayed
held for an SMS that was refused. It was not charged, but the customer could not use it until the CHF ended the sessions
(`sms_session_timeout_seconds`, one hour). The answer to a repeat also had no body, so no grant.

**Decision.** A request claims its key in Valkey before anything is done for it. The claim lives for `idempotency_claim_seconds`
(10) and is renewed while the request is being worked on. When the key comes again:

| The first request | The repeat |
|---|---|
| has been answered | gets the whole first answer: status, Location, body |
| is still being worked on | waits up to `idempotency_wait_max_ms`, then gets 503 with Retry-After 1 |
| ended without an answer to keep (an error), or its CHF died | is done, as if it were the first |

The SMSF asks again after a 503 already, with the same key (ADR-0862), and ends the session when it gets the answer.

**Rejected alternatives.**

- A longer wait: it moves the limit, and holds a thread of the CHF for each repeat.
- The claim without renewal, as long as the slowest request: after a crash of the CHF each repeat would wait that long.
- One key per request at the balance system only: the CHF would still open a second session with a CDR of its own.

**Not done (disclosed).**

- Errors are not kept: a repeat of a refused request is done again. A refused request holds nothing.
- The SMF sends no idempotency key. A repeated Update carries the same `invocationSequenceNumber`, and its usage is counted
  once (ADR-0804), but the CHF reserves for a further grant again. That stays in the same session and is given back at its end.
  A Create without an answer is not repeated by the SMF, and what the CHF held for it is not given back by the SMF.
  Update 2026-12-24: the SMF sends a key now, also when it asks a second CHF (ADR-0888).
- When Valkey cannot take the answer, it is not kept, and a repeat after the claim has run out is done again.
- Answers that a CHF of before kept are not read: a repeat across the upgrade is done again. Update the CHF with no SMS open.

**Verified.** `SmsCharging.ARequestThatComesAgainWhileItIsWorkedOnHoldsTheMoneyOnce` with the real SMSF and CHF and a balance
that needs 6 seconds: one reservation, given back. With the CHF of before the same test finds two. `ChfRepeatedRequests` has
five tests of the three cases with a real Valkey, among them a claim that outlives its time because it is renewed.
The 925 conformance tests and the 158 integration tests around charging that can run here pass; three were skipped.
