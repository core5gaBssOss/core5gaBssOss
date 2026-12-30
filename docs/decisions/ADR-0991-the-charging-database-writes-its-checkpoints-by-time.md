## ADR-0991: The charging database writes its checkpoints by time

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** In the 8 million CDR run after the v0.4.0 test, commits of the charging database took up to 1.6 seconds from 01:16:30 to 01:18:30 UTC, and 53 VoNR and VoLTE calls got the CHF's answer later than the 5 seconds their client waits.
A checkpoint had begun at 01:16:24, forced by the default `max_wal_size` of 1 GB; its sync took 16.5 seconds. An automatic update of the operating system and the compactions of Doris wrote at the same time.
ADR-0349 raised the limit to 4 GB on the machine of that time, but the value was never written into the Compose file or the steps of the load run.

**Decision:** `max_wal_size=4GB` for `postgres-chf` in Compose and in the steps of the load run.

- Checkpoints then normally follow `checkpoint_timeout` (5 minutes) and are spread over 90 % of it.

**Rejected alternatives.**

- *`synchronous_commit=off`.* Commits would not wait for the disk, but a crash could lose money movements that were already answered.

**Not done.**

- That this removes the late answers is not shown; a load run has to show it. The other writers on the disk remain. ADR-0974 lets calls of one connection be served side by side, which is the other half.
- The Helm charts expect a PostgreSQL from outside; its operator has to set the value.

**Verified.** The Compose file is valid, and a PostgreSQL 16 started with these options reports 4 GB.
