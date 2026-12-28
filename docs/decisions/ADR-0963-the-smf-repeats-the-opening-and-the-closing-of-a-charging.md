## ADR-0963: The SMF repeats the opening and the closing of a charging session until the CHF has answered

**Date:** 2026-12-28. **Status:** Accepted. For v0.4.0.

**Context.** TESTMASTER stopped the CHF's process for longer than the SMF waits (5 seconds) while phones set up sessions, and let it go on. The CHF
then worked on the Nchf_ConvergedCharging_Create requests that had arrived. The SMF had already refused those sessions and forgotten the requests, so
32 charging sessions stayed open at the CHF, without a CDR that closes them, and EUR 321.50 of five customers stayed reserved. Nothing at the CHF ends
such a session (ADR-0955). The code showed the same gap at the other end: the SMF sent Nchf_ConvergedCharging_Release once. If it was lost, the session
stayed open too, and its last usage was never charged.

**Decision.**
1. The SMF notes each Create and Release with its idempotency key before it sends it, in Valkey too, and strikes it off when the CHF has decided: any
   status below 500 except 401, 408 and 429. Otherwise it sends the same request again after 1 second, then after twice the time, at most every 30
   seconds, also after a restart. After 24 hours it gives up and logs the request as an error. A Create that no CHF can have got (no connection, no
   token) is not kept.
2. The repeated request has the same idempotency key (TS 29.500 5.2.8) and `retransmissionIndicator` (TS 32.291). The CHF gives the answer of the first
   time if it had worked on it (ADR-0880, ADR-0888), so that nothing is reserved or charged twice.
3. When a repeated Create is answered with 201, the SMF releases that charging session at once, without usage: the UE was refused long ago (ADR-0891).
4. The UE does not wait for any of this: a set-up without an answer is refused as before, and a sign-off ends as before.
5. Requests to one network's CHF wait together while it does not answer; one that always fails does not hold up the others.

This also covers the charging of visitors at both networks (N40 and N47, ADR-0919).

**Not done, disclosed.** The CHF itself still has no time limit for a session whose SMF never comes back (ADR-0955). When a CHF has not answered for
longer than it remembers a key (`idempotency_key_ttl_seconds`, 3600), a repeated Create opens a new session, which decision 3 closes; the one of the
first time then stays open. The Session Management Updates have their own repeat since ADR-0891.
An SMF that dies between the CHF's answer to a Create and its own note of the session loses that session; the window is milliseconds.

**Verified (2026-12-28).** `SmfLostChargingAnswer.*`: a real SMF and a CHF that works on requests but whose answers are lost, for a set-up and for a
release. `SmfChfRequests.*`: the list alone, after a restart, and with a request that always fails. The case of TESTMASTER is repeated there with this
version.

**Rejected alternatives.** A Release straight after the time-out: the SMF does not know the ChargingDataRef. A longer time-out: it makes the case rarer,
not impossible, and the UE waits longer. A time limit at the CHF only: TS 32.291 has no supervision of a session that has not reported, and a limit
short enough to help would end sessions of phones that are idle.
