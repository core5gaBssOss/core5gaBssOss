## ADR-1068: The console shows a database as its administrator sees it, wears the brand's colours, and has a manual

**Date:** 2027-01-01. **Status:** Accepted. User-directed: "Databases also needs detailed Tables and configuration similar to DB Admins", "Use always the icon color theme", "detailed documentation of the GUI on how to configure from start (systems,products etc.)". Changes the themes of ADR-1066.

**Context.** The page "Databases" of a function had an address and an answer time. What is in there, how large it is and who is connected needed a login on the database server. The console was dark on the left and white on the right, in colours that were not those of the logo. 396 setting names had no explanation on the screens, and there was no manual.

**Decision:**

- **Databases.** For each PostgreSQL and Doris database of a function: its tables (size, rows, indexes, rights of the function; one table with its columns, keys, rules, indexes and partitions), the server, its sessions and its settings. `GET /api/nodes/{node}/databases/{setting}` and `.../tables/{table}`, for whoever may read the settings of the function. Each look is in the audit trail.
- **How it reads.** PostgreSQL with the console's own login. Migration 23 gives it `pg_read_all_settings`, `pg_read_all_stats` and the right to connect, and no right on a table of another function. Doris with the login from the function's settings. Read-only, 5 seconds at most. The text of queries is not shown, and neither are settings that can hold a password.
- **Colours.** One theme from the logo (crimson, gold, silver, green, sky) for the whole screen, and "High contrast". White and Midnight are gone. Measured contrast: text 4.72 or more, edges of fields 3.89.
- **An explanation for every setting.** `gui/schema-gen/setting-help.txt` has one sentence for each setting that had no title. The schema generator refuses a new setting without one.
- **The manual** is `docs/console-manual/`: first start, monitoring, functions, setting up a network, products, customers, faults. The reference of all settings is generated from the schemas of the screens, and CI checks that it is current. The console links to the manual. **A change of a screen changes its chapter in the same PR.**

**Not done.**

- Server settings are shown, not changed, and there are no maintenance actions such as vacuum.
- Valkey: only the address and the answer time. More needs a Valkey user for the console.
- A PostgreSQL server other than the console's own is refused with a message. This can be the one of lawful interception.
- Operators and their roles, the audit trail and a list of charging records have no screen. The manual says so.
- Fields inside a setting have names, but most have no sentence of their own.
- The country and network code of the AMF is fixed in its program (`kOwnMcc`, ADR-0016). It is to become a setting.
- Nothing compares the currency of a product with that of a balance, and nothing converts. The manual warns of it.
- The link to the manual needs the internet. The manual is in English, and its pictures show sample data.

**Rejected alternatives.** *A database tool inside the console* (pgAdmin, Adminer): it shows rows of customers, can change everything, and brings a second sign-in. *The login of each function for PostgreSQL*: the console would hold a right to read all customer data. *The manual as a separate site*: it would drift from the code.

**Verified:** `Console.ShowsADatabaseAsItsAdministratorSeesItButNoRowOfIt` (rights, no row, no secret, refusals), with the other 20 security and 21 unit tests of the console. The statements on six PostgreSQL databases with data and on a Doris with 920,125 records (0.25 s). `render_smoke.py`: all 888 pages and the database view, no error. Not yet tried in a complete Compose installation or with Helm.
