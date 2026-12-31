## ADR-1053: The settings of every function are kept in PostgreSQL tables

**Date:** 2026-12-31. **Status:** Accepted: the user's decision of 2026-12-31 (ADR-1049). Steps 1 to 3 are built.

**Context.** ADR-1049 has the model, and the user chose PostgreSQL as the master of the settings. `node-config` (ADR-1022) is the only program that writes settings, and every function reads them through `nf_config::load()`.

**Decision:**

| Part | How |
|---|---|
| Who writes the tables | `node-config` alone. The functions stay as they are |
| Tables | one PostgreSQL schema for each function, made from the console's JSON schemas: a value is a column, an object a row, a list a row for each entry, a map a row for each key, with foreign keys and the allowed values |
| Reading a function's settings | put together from the rows to the same document as today |
| Bringing them to the functions | etcd, sealed as today, after PostgreSQL has them |
| PostgreSQL is down | running functions go on and new ones start from etcd; a change is refused |
| History | each version with who, when and each value before and after |

| Step | What |
|---|---|
| 1 | The tables and the way there and back, checked with the shipped settings of all functions |
| 2 | `node-config` writes AMF, SMF, UPF and CHF there, takes their present documents over, and sends them on through etcd |
| 3 | Measured with a restart of all functions and with changes under load; then the other functions |
| 4 | The names and further attributes of the 3GPP model (ADR-1049), each when its function honours it |

**Step 1, built:** `tools/nrm/settings_tables.py`. All 67 programs need 832 tables. Their 132 settings files, the shipped ones and those of the Compose installation, go through the tables and come back the same. No setting is kept as a document.

**Step 2, built:**

- **Tables:** first 79 for AMF, SMF, UPF and CHF, since step 3 829 for all 66 functions, and 4 common ones, in a database `settings` that only `node-config` logs in to (`deploy/db/migrations/settings/`). Each function has a migration, so a transaction, of its own: all tables in one need 18,492 locks, more than a PostgreSQL with its default settings has when others use it; the largest function (PCF) needs 3,653. `settings_tables.py write` makes them and the mapping in `node-config`; CI checks that both fit the console's schemas.
- **A change** is written to the tables, read back and compared in one transaction. Then etcd gets it. A value without a place in the tables is refused (400), and so is a change of an older version (409).
- **A program's start** needs etcd only. Every 2 seconds `node-config` brings what the start changed to PostgreSQL, and a newer version in PostgreSQL to etcd. When etcd has lost everything, the operators' changes come back from PostgreSQL.
- **History:** `GET /node-config/v1/nodes/{node}/history`, and on the console's node screen: when, who, which setting, before and after.
- **Secrets:** what the console's schemas call a credential, or has a password in it, is sealed in its column and in the history. The console names it without the value.
- `settings_database_url` empty: etcd alone keeps the settings, as before.

**Step 3, measured** on a laptop with three etcd members and one PostgreSQL server, all local, 31 December 2026:

| | etcd only | with the tables |
|---|---|---|
| 60 starts at once (AMF, SMF, UPF, CHF), in all | 0.20 s | 0.29 s |
| a change, middle of 30 (the four functions) | 6 to 9 ms | 15 to 26 ms |
| the slowest of 120 changes | 11 ms | 31 ms |
| a change, middle of 30, of the functions with the most tables (PCF 228, HSS 47, NWDAF 34) | 10 to 12 ms | 35 to 47 ms |
| the slowest of 90 of these | 14 ms | 74 ms |

The settings of the running functions do not pass PostgreSQL, so their traffic does not feel it. After this all functions got their tables.

**Not done:**

- Step 4, but for its first part, the profile at the NRF (ADR-1055). `node-config` itself keeps its own file: it cannot ask itself.
- The next release needs migrations that change these tables. The tool writes only the first ones; after a release those files may not change.
- An older version in PostgreSQL than in etcd, for example after a restored backup, takes the one of etcd.
- Settings changed by an environment variable are in the tables as the program reports them.
- The history is never shortened.

**Rejected alternatives.** *Each function reads PostgreSQL itself*: 60 programs with one more database to wait for at their start. *A distributed database (YugabyteDB)*: useful when several sites write, slower for each write; it speaks PostgreSQL, so it stays possible. *CockroachDB, MongoDB*: their licences are not approved by the OSI. *One JSON column for each function*: a document again.

**Verified,** 31 December 2026:

- `test_settings_tables.cpp`, 9 tests against a PostgreSQL server.
- `scripts/test/node-config-cluster.py`, 75 of 75 with the real programs, three etcd members and PostgreSQL: with PostgreSQL stopped a change of the AMF is refused (503) and the AMF starts again with its settings.
- `scripts/test/postgres-failover.sh`, 19 of 19: only the certificate of `node-config` opens the database.
- Not tried: the whole Compose or Kubernetes installation with it, and the console's history against a real `node-config` with tables.

**First complete installation (31 December 2026, commit 15996746).** An empty Compose installation of v0.6.0: 63 of 65 functions had their settings in the tables. `li-admf` and `oam-gui-bff` had not: their Compose files have comment lines (`"//"`), which counted as unknown settings. They ran from etcd all the same. A comment is no setting now, and the check of the shipped files includes `deploy/docker/*.compose.json`. Test: `SettingsInTables.ACommentOfAFileIsNoSetting`.
