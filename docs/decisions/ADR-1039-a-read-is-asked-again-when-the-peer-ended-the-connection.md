## ADR-1039: A read is asked again when the peer ended the connection

**Date:** 2026-12-31. **Status:** Accepted.

**Context.** The SBI client keeps its connections. When a function restarts, a request can go out on the old connection just as it ends. libcurl then repeats the request on a new connection by itself, whatever its method, if the peer has sent no byte of an answer. It does not when the sending failed: then the caller gets "Failed sending data to the peer", although the function is there again. Found by `SliceManagementE2E.APhoneUsesASliceFromItsOrderToItsEnd`, which restarts the slice manager: it failed in 2 of 6 runs of the slice tests.

**Decision:** a GET or HEAD that met the end of a kept connection is sent once more, on a new connection and within the time that the request still has. RFC 9110 9.2.2 allows it for such methods.

**Rejected alternatives.**

- *The same for POST.* A charging request could count twice. The caller decides, as before.
- *The same for PUT, PATCH and DELETE.* The second answer can differ from the first (404 after a DELETE, 412 with `If-Match`), and a caller would take a success for a failure.
- *A new connection for each request.* TLS set-up for each request costs far more than the rare repetition.

**Limits.**

- A POST whose sending failed still fails. What happens then is up to each procedure: the CHF's clients have their own rules (ADR-0889).
- libcurl's own repetition also covers POST. A peer that carried a request out and ended before the first byte of its answer gets it twice. This was so before this ADR, and libcurl has no option against it. Which procedures notice the second request is not checked here.

**Verified:** `EndedConnection.NoGetFailsWheneverItsOldConnectionEnds` ends the kept connection at 400 moments around a request. No GET fails. For comparison it does the same with POST, which has no such repetition: 8 and 9 of 400 failed in two runs, all with "Failed sending data to the peer".
