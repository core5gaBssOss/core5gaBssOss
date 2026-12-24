## ADR-0888: A second instance takes over, and nothing is charged twice

**Date:** 2026-12-24. **Status:** Accepted.

**Context.** Gap OPS-03 of ADR-0860 asks for an instance that is killed under load, with nothing charged twice. Two CHFs can
share their Valkey and PostgreSQL, but the SMF knew one address. And a CHF that died in the middle of a request left it half
done: money held for a session that nobody knew, or a debit that a repeat would make again. ADR-0880 left open that the SMF
sends no idempotency key.

**Decision.**

1. **Every NF has the setting `sbi_alternatives`**: a list of `{api_root, alternatives, answer_timeout_ms}`, also on the
   operator screens. The SBI client goes to the next instance

   | when | with |
   |---|---|
   | there is no connection | any request |
   | there is a connection and no answer in `answer_timeout_ms` (5000) | GET, PUT, DELETE, or an idempotency key |
   | the answer is 503 without Retry-After | any request (RFC 9110 15.6.4) |

   It stays with the instance that answered until that one fails. If the others cannot be reached, it goes back to the one
   that took the connection but was slow.
2. **The SMF sends an idempotency key** (TS 29.500 5.2.8) with each charging request, and the same one when it asks again.
   After a 503 with Retry-After it asks again for up to 15 s: the time in which the claim of a dead CHF runs out.
3. **The CHF can finish what another one began.** Each step is stored under the request's key: the session that a Create
   opened, the reservation and its grant, the start and the end of a Release. The balance system knows its own keys already
   (ADR-0862). So a repeat does the steps that are missing, and only those.

**Rejected alternatives.**
- A virtual address or a load balancer in front of the CHFs: it finds the living one, but still needs 2 and 3, and it is
  one more thing that can fail.
- Asking the NRF for another CHF: the lab's CHF registers no services there yet, and the SMF must also go on when the
  NRF is away. The list can later be filled from the NRF.
- Doing it in the SCP: it may not repeat a request that the target may have got.
- One step for everything (a transaction over Valkey and the balance system): they are two systems.

**Limits.**
- Only instances that share their state may stand in one list. Nothing checks that.
- Valkey and PostgreSQL are single in the lab. When one of them is gone, the second CHF does not help (ADR-0500).
- A session whose request was interrupted waits until the claim has run out: 10 s, `idempotency_claim_seconds`.
- A DELETE that is repeated after a lost answer may get 404.
- After a repeat the rating decision and the audit trail can have two entries for one request. The spending counter can miss
  one request's amount.
- A price that is changed between the crash and the repeat counts for the repeat.
- If the second CHF dies too while it undoes a refused request, the reservation can stay until the session ends.
- An error of the SCP does not lead to another instance: with an SCP that is its work.
- The PCF's subscription to spending limits (N28) has no key: after a lost answer it is not repeated.
- The PCF does not tell the SMF the addresses of a primary and a secondary CHF (`chargingInfo`), and the CHF sends no
  `sessionFailover`. The setting is the only source.
- The second CHF does not take over Diameter (Gy, Ro) or CAP connections: those peers have to connect to it themselves.

- When both CHFs fail during a Create, the SMF gives up, and money that was held for it stays held.

**Verified.** `scripts/test/failover-in-containers.sh`: 31 simulated phones, 62 charging sessions, about 9 usage reports a
second. The first CHF is killed while 15 of the phones connect.

| | killed (3 runs) | stopped for 12 s (1 run) |
|---|---|---|
| the SMF goes to the second CHF after | 0.3 s | 3.3 s (`answer_timeout_ms` 3000) |
| sessions opened, ended | 62, 62 | 62, 62 |
| octets of the UPF and of the charging records | equal, about 140.8 million | equal, 140705988 |
| money: records and balances | equal | equal |
| still held | 0 | 0 |

An earlier run with a killed CHF failed: 3 of 62 sessions were never ended and held 3.30 EUR. The second CHF answered them
later than `answer_timeout_ms`, and the client gave up at the dead one. That is why it now goes back.

`tests/integration/test_chf_failover.cpp`: two real CHFs; the scripted balance system kills or stops the first one right after
it booked the money, in a Create, an Update and twice in a Release. Held once, charged once. All five tests fail with the CHF
of before. `tests/conformance/test_alternatives.cpp` (7 tests) has the client's choices. Failover of other NFs was not tried
with this setting, and not between two hosts.
