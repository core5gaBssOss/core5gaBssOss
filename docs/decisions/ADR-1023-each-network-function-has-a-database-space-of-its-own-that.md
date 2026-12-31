## ADR-1023: Each network function has a database space of its own that survives a failure

**Date:** 2026-12-30. **Status:** Accepted (user, 2026-12-30: "Each NF should have its own schema or small DB", high availability, no single point of failure). Built for the Compose lab but for the parts under Limits.

**Context.** Checked in the settings and the code on 2026-12-30:

- Seven programs use the PostgreSQL database `charging` with the same administrator login. The tables are in one schema for each owner, but nothing stops a program from reading the others.
- `provisioning` writes into the schemas of four others with SQL: `balance_mgmt` (40 places), `subscriber_mgmt` (28), `product_catalog` (6), `party` (1). `roaming-interconnect` writes agreements into `subscriber_mgmt`.
- 21 nodes share one Valkey. Each has a login of its own; most keep their keys in the same logical database.
- PostgreSQL, Doris and Keycloak run once each in Compose. Only Kafka has three members, and one Valkey cluster has replicas (the UDSF).

**Decision.** One kind of store for one kind of data, and in it one space for each network function:

| Data | Store | Own space | Survives a failure by |
|---|---|---|---|
| Settings, state of the nodes | etcd | a key space for each node | three members |
| Live sessions and contexts | Valkey | a login that reaches only its own keys | a primary, a replica and three watchers (Sentinel) |
| Customers, products, balances, subscribers, messages | PostgreSQL, documents as JSONB | a database or a schema, and a login | two servers, and Patroni (MIT) that changes over |
| Charging records | Doris | a database | not yet |

- **Logins without a password.** A program logs in to PostgreSQL with its own certificate over TLS 1.3 (`verify-full`). Before, the lab let anyone in as the administrator.
- **Rights.** A program reaches its own schema (`deploy/db/charging/80-owners.sql`) or owns its own database (`deploy/db/databases.sql`). `provisioning`, `roaming-interconnect` and `subscriber-management` get rights on just the tables of others that they use today, by name, until they ask the owners.
- **PostgreSQL** confirms a write when both servers have it, so a failure loses nothing that was confirmed. With one server left, that one goes on alone. A program names both servers and takes the one that accepts writes.
- **Valkey** copies asynchronously: what was written in the last moment before a failure can be lost. The NFs ask the watchers for the primary (`?sentinel=core` in `redis_url`).
- The databases of the UDR, the ADRF, the SMSC and the MMSC move from four single servers to the pair. `make lab-upgrade` moves the data, and `make lab-rollback` moves it back.

**Rejected.**

- MongoDB: its licence (SSPL) is not an open-source licence of the OSI, which this project needs. PostgreSQL stores documents too, with transactions, which money needs. FerretDB (Apache-2.0) offers the interface of MongoDB on PostgreSQL if a program ever needs it.
- A PostgreSQL server for each function: more than 10 servers, each with a standby, for data that fits in one.
- One store for all data: sessions need memory, charging records need columns, settings need a majority vote.

**Found by the tests, and corrected.**

- The names of the Valkey servers for the watchers: looking up the name of a stopped container took five seconds, which kept the watchers from choosing a new primary. They use addresses.
- The rights of an NF in Valkey did not include `INFO`, which its client asks for the role of a server. No NF would have started with the watchers.
- `provisioning` lacked rights on six tables and two counters, so orders failed. `scripts/db/check_rights.py` compares the SQL of each program with its rights now, in CI too.

**Limits.**

- Doris runs once. While it is down, the CHF keeps its records in a journal only if `cdr_journal_dir` is set.
- The database of the warrants (LI) has its own single server, apart from the others on purpose. Keycloak runs once, on the pair.
- All servers of the lab are on one machine: that protects against the failure of a program, not of the machine.
- The certificates of etcd let Patroni reach the settings of the nodes too; they are encrypted there.
- `provisioning` still writes into the schemas of three others.
- The Helm charts have no PostgreSQL pair and no watchers; `redis_url` and the database settings name the ones of the operator.
- The move of the data at an upgrade from v0.4.0 was run on 2026-12-31, with the faults that ADR-1033 corrects.

**Verified.** 2026-12-30:

- `scripts/test/packages-in-containers.sh` with the logins: 55 packages, 168 customers, 435 charges, none wrong.
- `scripts/test/postgres-failover.sh`, 17 checks: refused logins and tables; the primary killed while a client wrote: 17 to 18 seconds without writes, and every confirmed row was there (114 and 145 rows).
- `scripts/test/valkey-failover.sh`, 11 checks: refused keys and commands; the replica took over within 6 to 16 seconds. The client of the NFs found it by itself: nothing could be written for 4.4 seconds.
