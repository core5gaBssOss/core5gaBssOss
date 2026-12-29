## ADR-0974: The CHF serves the sessions of one Diameter connection side by side

**Date:** 2026-12-29. **Status:** Accepted. Goes into v0.5.0.

**Context.** The CHF had one thread for each Diameter connection (Gy, Ro, Rf, Sy) and served its requests one after
the other. An IMS node sends all its calls over one connection. In the 8 million CDR run on the test machine 32
callers shared four connections. Its SSD is slow to flush about once a minute; while one commit waited, the calls
behind it on the same connection waited too. In the first hour 19 % of the calls and messages started late, and half
of the Ro calls held a caller for 0.05 s but one in twenty for more than 12.4 s. None failed.

**Decision:** each connection has `diameter_lanes_per_connection` lanes (8 in `config/chf.json`, 1 to 256, also on
the operator screen).

- A lane is a thread with its own HTTP clients and its own list of sessions. The Session-Id decides the lane, so the
  requests of one session are still served in their order, and a repeated request meets the first one's lane.
- The thread that reads only shares out. It still answers the watchdog and applies the limit of requests per second.
- Answers can overtake each other between sessions. RFC 6733 lets them: the peer matches them by the Hop-by-Hop
  Identifier.
- A lane takes 10,000 waiting requests; then the answer is DIAMETER_TOO_BUSY.
- When the peer goes away, what it had sent before is still served, then the threads end.

**Limits.** Sessions that fall into one lane still wait for each other. Two sessions of one account wait for the
same row in the balance, as before. Each connection costs 8 threads and 16 HTTP clients. The slow flushes stay.
CAP (CAMEL) keeps one thread for each connection; it is not part of this change.

**Rejected alternatives.** *A pool of threads for all connections:* the order within a session would need a lock per
session. *More connections in the load generator only:* a real IMS node would still wait.

**Verified:** `chf_calls_integration_tests` 8 of 8, `chf_repeated_requests_tests` 5 of 5, the other
Diameter tests (`ChfDiameterRar`, ceilings, attributes) 19 of 19, `li_chf_e2e_integration_tests` 3 of 3. In
`ChfDiameterLanes.ASlowCallDoesNotHoldUpAnotherOneOfTheSamePeer` a call is held up in the balance; another on the
same connection is answered meanwhile, and the three requests of the first are answered in order and billed right.
With one lane the same test fails. That this caused the late starts follows from the code and fits the measurements
of the test machine. Not measured: the late starts of a load run with this change.
