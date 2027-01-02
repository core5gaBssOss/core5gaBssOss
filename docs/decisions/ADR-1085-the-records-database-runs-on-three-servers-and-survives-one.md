## ADR-1085: The records database runs on three servers and survives one

**Date:** 2027-01-02. **Status:** Accepted (point 10 of the v0.6.0 scope, ADR-1024: no single database server whose loss stops or loses anything).

**Context.** All charging records, the usage features and the analytics data are in Apache Doris. Until now it was one server with one copy of each row. If its disk broke, the records since the last backup were gone.

**Decision.** Doris runs on three servers, in the Compose lab and in the Helm chart. Each holds the catalogue (FE) and the rows (BE), and each row is on all three.

- `deploy/db/doris/server.sh` starts a server. The servers know each other by name, because an address changes when a container is made again. The start script of the image registers addresses and keeps one copy.
- `deploy/db/doris/tables.sh` makes the tables and raises existing ones from one to three copies, the coming days first. It may run again at any time.
- A load is stored when two of three servers have it. The CHF, the NWDAF and the ADRF know all three servers, and the CHF keeps its records on disk until Doris has them (ADR-0861).
- An installation of v0.5.0 keeps its volume, which becomes the first of the three. One server can go on alone with what it has (`DORIS_SERVERS` with only its name) for the way back and for the loss of two.

**A fault found on the way.** `migrate-cdr-key.sh` took a question that failed for the answer "old table" and rebuilt the whole records table for nothing. Nothing was lost, but it takes long and needs the disk space twice. It now stops. v0.5.0 has this fault too.

**Rejected alternatives.**

- *Two servers.* Neither part has a majority when one is lost.
- *Servers for FE and BE apart.* Six containers for the same safety; the load of a lab does not need it.
- *A copy by backup only.* It loses what came after the last backup.

**Limits.**

- Three times the disk space, and about 3 GB of memory for each server. With 2 GB each Doris refused queries.
- With two of three servers lost nothing is stored or changed until one is back or the last one is started alone.
- After the leader was killed no record could be stored for about 20 seconds, and reading needed 40 seconds. The CHF answers without waiting when it has a journal (ADR-0889).

**Verified.** 2027-01-02 on one machine, with the containers of the Compose lab and 100,000 rows made with v0.5.0. All three servers ran after 151 s, all 2,522 copies were there after another 145 s, with the same checksum, also after the containers were made again with other addresses. The leader was killed while rows were loaded: 19,600 acknowledged, 19,600 found on each of the three servers, the longest load took 21.6 s, and two other loads were refused and repeated in that time. With two servers lost, the last one started alone with all 119,600 rows and took a new one; two empty servers joined it, and had all copies after 70 s. `scripts/test/migrate-cdr-key.py` passes, and fails with the old script. Not tried: three separate machines, the Helm chart in a cluster, `upgrade.sh` with this change, and the load of a release run.
