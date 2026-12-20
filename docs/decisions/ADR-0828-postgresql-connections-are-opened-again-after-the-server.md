## ADR-0828: PostgreSQL connections are opened again after the server closed them

**Date:** 2026-12-20. **Status:** Proposed.

**Context.** On the v0.3.3 main run (2026-12-20) PostgreSQL was stopped for 1 h 36 min and started
again. The UDR, CHF, product catalog, balance management, subscriber management and provisioning
stayed broken until each was restarted by hand. `pqxx::connection` never reconnects, and
`nf_config::PgPool` opened its connections once, at start-up.

**Decision:** New `nf_config::PgConnection` (`libs/nf-config/include/nf_config/pg_connection.hpp`)
keeps the connection string and, before each use, opens the connection again if the server has
closed it. The pool uses it, so every pool user is covered. So do the single connections of
subscriber management, roaming interconnect and the UDR's expiry sweeper.

- The check costs one `poll()` without waiting. Nothing is due on an idle connection (no NF uses
  LISTEN), so readable data means the server said goodbye.
- It runs before use, not after a failure. No statement is sent twice, so no balance is changed
  twice.
- While PostgreSQL is down, requests get 500 SYSTEM_FAILURE as before, and the NF recovers with the
  first request after it is back.

**Not covered (disclosed).**

- A request that is in a transaction when the server goes away fails. The caller decides whether to
  send it again.
- A server that vanishes without closing (power cut, network cut) is not seen by the check; the
  statement then fails after the TCP timeout.
- Start-up is unchanged: an NF that cannot reach PostgreSQL at start exits (ADR-0077 rule).
- The CHF's and NWDAF's Doris connections (MySQL protocol) are not part of this change.

**Rejected alternatives.**

- Run the failed transaction again: the server may have committed it before the connection was lost.
- Exit and let the container restart: loses the NF's other work for a database restart.
- `SELECT 1` before each use: one round trip more for every request.

**Verified.** `UdrDbPool.ReadsAnswerAfterTheServerClosedEveryConnection`: the real UDR with its real
PostgreSQL; the server ends all of the UDR's connections and the next six reads answer. Without the
check they answer 500. The other services that use it were built, not run through a restart.
