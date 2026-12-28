## ADR-0958: A reservation that no session counts is given back

**Date:** 2026-12-28. **Status:** Accepted. Found in the v0.4.0 pilot, for v0.4.0 (user decision: fixed before the rate test and the 30M run).

**Context.** The CHF asks the balance to hold money and then counts it in the session's data in Valkey; the end of the session gives back what it counted.
In the pilot Valkey restarted between the two: the balance held EUR 0.05 that no session knew of, for ever. A CHF that dies at that moment does the
same. The outbox of ADR-0862 already undid a reservation, but only when the balance did not answer.

**Decision.**

1. The CHF writes the undoing of a reservation to the outbox (`chf:settlement:open`) before it asks the balance, and takes it away when the session
   has counted the reservation or the balance has refused it. Without the note the balance is not asked.
2. The outbox looks at a note that stays when the request can no longer come again: after `settlement_retry_seconds` and twice
   `idempotency_claim_seconds`, 30 seconds as shipped. Until then another CHF that repeats the request finds its reservation (ADR-0888). One mark in the session's data (`added:<key>`) decides, in one
   step: either `add_grant` set it, and the note is dropped, or the outbox sets it to `undone` and gives the money back. Both cannot happen. The undoing
   repeats the reservation with its own idempotency key, so it does not matter whether the balance ever had it.
3. A request that counts its reservation too late finds `undone` and gets no units. The same request again makes a new reservation.

This holds for every way into the CHF: Nchf, Diameter Gy and Ro, CAP.

**Not done (disclosed).** The cost is one more command to Valkey for each reservation; the rate test measures it. Data that Valkey itself loses in a
crash are lost here too. A session over `Nchf` that its client never ends still keeps what it counted (ADR-0955).

**Verified (2026-12-28).** `ChfReservation.MoneyThatNoSessionCountsIsGivenBack`: the test keeps the balance from answering with a lock on the account,
drops the CHF's connections to Valkey or kills the CHF, and lets the balance go on. The money comes back and nothing is debited. A note that stayed
for a counted reservation changes nothing, and a request that comes again after the undoing is granted. The CHF before leaves the money held in both
cases.

**Rejected alternatives.** Undo at once when Valkey fails: the write may have landed although the CHF saw an error, and the money would be given back
twice; a dead CHF undoes nothing. Ask the balance at the end of a session what it holds for it: a new operation that TMF654 does not have, and
nothing for a session whose own data were not written.
