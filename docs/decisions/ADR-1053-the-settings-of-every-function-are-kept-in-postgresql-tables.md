## ADR-1053: The settings of every function are kept in PostgreSQL tables

**Date:** 2026-12-31. **Status:** Accepted: the user's decision of 2026-12-31 (ADR-1049). Step 1 is built.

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

**Step 1, built:** `tools/nrm/settings_tables.py`. The shipped settings of all 67 programs go through 832 tables and come back the same. No setting is kept as a document.

**Not done:**
- Steps 2 to 4: no program uses the tables yet.
- Secrets are sealed in etcd today. In the tables they must be sealed too, column by column, before step 2.
- The check is run by hand, not in CI. It has only the shipped settings, not those with every optional member.
- The 832 tables are what our functions read. The rest of the 2,836 of ADR-1049 follow in step 4: a setting on a screen that no function reads would mislead.

**Rejected alternatives.** *Each function reads PostgreSQL itself*: 60 programs with one more database to wait for at their start. *A distributed database (YugabyteDB)*: useful when several sites write, slower for each write; it speaks PostgreSQL, so it stays possible. *CockroachDB, MongoDB*: their licences are not approved by the OSI. *One JSON column for each function*: a document again.

**Verified:** `settings_tables.py check` against a PostgreSQL server, 31 December 2026: 67 of 67 the same.
