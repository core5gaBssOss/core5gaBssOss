## ADR-0956: A store connection that was idle is opened again before its next use

**Date:** 2026-12-28. **Status:** Accepted. Found in the v0.4.0 pilot, for v0.4.0.

**Context.** A restart of Valkey closes the pooled connections of all NFs. An NF notices it only at the next command on each of them, which then fails. In the
pilot a login failed 36 minutes after a restart: the AUSF had not used that connection since, and answered 500. The phone got in on its second attempt.

**Decision.** `nf_config::connect_redis_or_die` and its cluster counterpart set the pool's `connection_idle_time` to 10 seconds, unless the URL gives
one. redis++ then opens an older idle connection again before it is used. This is in the shared library, so it holds for every NF that connects through it.

**Not done (disclosed).** Under traffic a connection is not idle, so the first command on each one after a restart still fails; in the pilot these were
16 requests of the CHF. An NF with little traffic opens its connections more often; the cost was not measured. PostgreSQL and Doris connections are
not touched.

**Verified (2026-12-28).** `StoreRestart.AConnectionThatDiedWhileIdleDoesNotFailTheNextCommand`: a relay before Valkey closes both connections of a pool,
and the commands after the idle limit work; without the limit the test fails.

**Rejected alternatives.** Repeat a command after `ClosedError`: the store may have done it already, and a counter or a claim would be done twice. A
ping before each command: a round trip more for each one.
