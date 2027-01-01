## ADR-1069: The console shows the load of databases and of the event bus, the system as blocks, and full names

**Date:** 2027-01-01. **Status:** Accepted. User-directed: "Dashboard Database side where it needs also features of PgAdmin / Doris DB performance / Kafka Performance / Improvements / workload details", "give a small related block diagrams for the systems integrated", "Expanded info (CHF - Charging function) ... along with Standard Number", "Documentation needs more enhancements". Extends ADR-1068.

**Context.** The console showed how data is kept (ADR-1068), but not how hard a database works, which statement takes the time, or what to do about it. The event bus was not on any screen. Nothing showed how the 67 functions belong together, and a short name such as NSSAAF tells a newcomer nothing.

**Decision:**

- **Load.** `.../databases/{setting}/pulse` has counters and figures of the moment; an open page asks every five seconds and draws the rates. `.../load` has the costly statements, the busiest tables, indexes, waits and blocked sessions. PostgreSQL from its statistics views and `pg_stat_statements`, Doris from `information_schema`, `SHOW BACKENDS` and its audit log of the last hour.
- **Event bus.** Brokers, topics, copies, readers and how far they are behind, with the admin functions of librdkafka, which the CHF already uses. The brokers come from the settings `*event_bus_brokers`. No message is read.
- **Statements without values.** Every text and number in a statement is replaced before it leaves the console's server, also when the database has done so already. Statements that differ only in values are one line. This takes back "the text of queries is not shown" of ADR-1068.
- **Improvements.** Fixed rules in `database_load.cpp` name what is wrong, why it matters and what to do, with three degrees of urgency and the command where there is one. The console carries nothing out.
- **One list.** Monitoring > Databases and event bus has each store once, with the functions that use it (`GET /api/databases`).
- **The server must count its statements:** `pg_stat_statements` in `shared_preload_libraries` of `postgres-chf`, and the extension in the console's database (migration 23, not released yet). Without it the other figures are there, and the console says what is missing.
- **Block diagrams.** The overview has the main systems with their live state and reference points. Each function has its neighbours, from the list of reference points and the addresses in its settings, so nobody has to maintain them.
- **Full names and specifications** of all functions in `gui/schema-gen/function-names.txt`. The schema generator refuses a specification that is neither in `specs/` nor in the sources of the function.
- **Manual.** Four new chapters: databases and event bus, complete examples, running the network, glossary; a reading path for each role; three diagrams.

**Not done.**

- No command is carried out from the console, such as a vacuum or ending a session.
- The charts begin when the page is opened. The history of months is for Prometheus.
- Valkey: no load. More needs a Valkey user for the console.
- A PostgreSQL server other than the console's own is refused, as in ADR-1068.
- Doris is asked with the login from the function's settings. If that login may not read the audit log, the history and the statements are missing.
- Kafka with a sign-in or TLS: our event bus has neither, and the console cannot do it either.
- The limits in the rules, such as 100 ms or 75 percent, are in the code and not settings.
- The system diagram has the main connections only, chosen by hand. The neighbours of a function are complete as far as the list of reference points is.

**Found with it.** `roaming.idx_interconnect_partner` and `roaming.idx_icagreement_partner` are the same index. To be removed by a later migration. A purchase with `renew` is not repeated once its product is out of sale; the manual says so now.

**Rejected alternatives.** *pgAdmin and Kafka UI inside the console*: they show rows and messages of customers and bring their own sign-in. *A model that proposes improvements*: fixed rules can be tested and explained. *The metrics pages of Doris over HTTP*: a second way in, without a login.

**Verified:** `Console.ShowsHowHardADatabaseWorksAndWhatWouldMakeItBetter`; the other security tests of the console; `WithoutValues.*`, `Improvements.*` and `EventBus.*`, the last one also against a Kafka 3.9 with three messages and a group that is two behind. The real code against PostgreSQL 16 with and without `pg_stat_statements`, and against a Doris 4.1.3 with 922,335 records (0.26 s). `render_smoke.py`: 888 pages, the load of a database and the event bus. Not yet tried in a complete Compose installation or with Helm.
