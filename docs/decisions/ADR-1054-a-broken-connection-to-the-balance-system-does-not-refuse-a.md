## ADR-1054: A broken connection to the balance system does not refuse a customer

**Date:** 2026-12-31. **Status:** Accepted. After the first start of the load run of v0.5.0.

**Context.** The run stopped after 87,611 records. A prepaid customer with EUR 101 started a call, and the CHF gave no units.

- The CHF had asked the balance system which balance the customer draws from, and had no usable answer after 12 ms. The balance system logged nothing. So a kept connection probably broke; the CHF did not log the reason, and it cannot be found any more. ADR-1039 describes such a fault.
- The CHF then gives nothing, which is right (ADR-0862). But one broken connection is no reason to refuse a call.
- The test tool ended the run at once, because over Diameter and CAP it did not count a failed request as it does over HTTP.

**Decision:**

- **A request that decides on a grant is sent once more when its connection breaks**: which balance the customer draws from, the reservation of money, and the reservation of included units (`nfs/chf/src/balance_request.cpp`).
- That cannot hold money twice: a reservation has an `idempotency-key`, and the balance gives the first answer again. If the first request is still under way, the second one waits for it.
- A request that timed out is not repeated. The network waits for the answer, and a balance system that is busy would get twice the load.
- **What went wrong is logged**: the error of the connection, or the status and the text of an answer of 500 and above.
- `equal_traffic.py` sets a customer aside who gets no units over Diameter or CAP, names them, and goes on. As over HTTP, the run ends when more than 20 requests and more than 0.1 % failed.

- **ADR-1039 is part of v0.5.0 too**: every function asks a GET again that met the end of a kept connection.

**Rejected alternatives.**

- *Repeating a POST in the SBI client, for every function.* It may have been carried out, and only the caller knows whether the other side recognises it.
- *Repeating more often.* If the second connection breaks too, the balance system is not there, and the settlement outbox does the rest.

**Limits.**

- Why the connection broke was not known. It happened again, and the log said it: the CHF very probably had no open files left, so no connection broke (ADR-1060).
- Every other status than 200 below 500 still means "the customer's own balance".

**Verified:** `ChfBalanceRequest.*` through a connection that is cut after the server has carried out the request: no answer without the repetition, an answer with it; one repetition only; none after a timeout or a 500. `test_equal_plan.py`: the other customers go on after one without units over Diameter and over CAP. That a reservation with the same key holds the money once was tested before (ADR-0862). In an empty Compose installation with every function: 52,750 of 52,750 CDRs of 1,080 customers in 500 cases and segments, no wrong charge and no wrong balance.
