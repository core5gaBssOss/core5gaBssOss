## ADR-1112: Each function has business tables with a screen of their own

**Date:** 2027-01-02. **Status:** Accepted (the user: "table MUST BE available in GUI as business screens to configure the capabilities", an ADR for all functions).

**Context.** What an operator works with every day, such as stolen devices, kinds of SMS or who may locate whom, is not a setting. It has many rows, changes often, and belongs on a screen of its own, not in a list inside the settings. Each of the 78 functions needs such tables sooner or later, so the way has to be the same for all.

**Decision.** This is the rule for every function:

- **One declaration for each function**, `bss/node-config/src/function_tables/<function>.json`: tables, columns, types, limits, help, and the standard that a table comes from. `tools/tables/function_tables.py` writes the migration from it, and CI checks that declaration, migrations and logins agree.
- **A database `functions`** in the PostgreSQL pair, one schema for each function. `node-config` owns it. A function has a login of its own, which reads its tables and changes only those that it writes itself.
- **node-config changes the rows.** It checks each value, takes a change as a whole or not at all, refuses a change of a row that somebody else changed meanwhile, and keeps who changed what, why, and what was there before.
- **The console draws the screen from the declaration**, under **Network data**: search, add, change, delete, read from a CSV file, and the history. Permissions `function_table:read` and `function_table:change`; a reason is always needed; the audit trail has each access.
- **The function has the change after about two seconds** (`nf_config::TableCopy`), without a restart. It keeps its rows while PostgreSQL is away.

The first tables: **devices of the EIR** (`eir.equipment`: an IMEI or its first digits, for all or for one subscriber, permitted, prohibited or tracked, with reason and end) and **SMS message types** (ADR-1113). A table is done when it has its effect in the function, its screen, and a test of both.

**Rejected alternatives.**

- *An interface for operators in each function.* 78 interfaces with rights of their own, and no change while a function is down.
- *More lists in the settings.* All rows in one document, with one version, and no search.
- *A screen written by hand for each table.* They would differ, and each new column would need a release of the console.
- *The console writes into the database.* Then the checks are in two places.

**Limits.**

- No second person has to approve a row, as for settings. A list of stolen devices has to work at once; the history shows who did it.
- A function reads the whole table after each change. That is fine for some hundred thousand rows, not for many millions.
- Tables of lawful interception are not possible here; those functions stay apart.
- Until the EIR has read its table once it answers 503, so that no prohibited device gets in. A device in no row gets the answer of the older setting `equipment_lists`.

**Verified.** 2027-01-02: `function_tables_tests` with a real PostgreSQL (rows, history, two operators, wrong values, pages, the function's own login, a lost connection), `Console.TheBusinessTablesOfTheFunctions`, `render_smoke.py` with each table.
