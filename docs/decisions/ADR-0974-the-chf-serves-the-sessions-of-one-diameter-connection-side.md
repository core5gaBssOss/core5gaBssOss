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

**Update 2026-12-30: 32 lanes, and measured with a slow database.** The late answers in the 8 million CDR run became lost calls: 62 clients waited longer than their 5 seconds.
`scripts/test/slow-database-in-containers.sh` makes that situation: 700 VoNR and VoLTE calls, 20 a second from 32 callers over four connections, while every commit of the balance takes longer for some seconds.
With one lane the CHF works as before this decision.

| Lanes, database connections of the balance | One commit takes | For | Customers | Calls without an answer in 5 s |
|---|---|---|---|---|
| 1, 16 | 1.0 s | 15 s | 200 | 64 of 700 |
| 8, 16 | 1.0 s | 15 s | 200 | 13 and 8 of 700 |
| 32, 32 | 1.0 s | 15 s | 200 | 6 of 700 |
| 1, 32 | 1.0 s | 15 s | 20,000 | 64 of 700 |
| **32, 32** | 1.0 s | 15 s | 20,000 | **1 of 700** |
| 1, 16 | 0.6 s | 15 s | 200 | 59 of 700 |
| 8, 16 | 0.6 s | 15 s | 200 | 0 of 700 |
| 32, 32 | 1.6 s | 5 s | 200 | 0 of 700 |

- `config/chf.json` has 32 lanes now: with 8, several calls often share a lane while others are empty. `db_pool_size` of the balance management is 32 in place of 16. Each Diameter connection then costs 32 threads.
- Not zero: a call can still wait behind others of its lane or of its customer. Each row is one run. The slowness is made with a wait in the database, not with a busy disk, and the load run has not been repeated.
