## ADR-1075: The installed version is in the database and on every screen

**Date:** 2027-01-01. **Status:** Accepted (user, 2027-01-01: every screen shows the version; it is in a table, not compiled into the code).

**Context.** Nobody could see on the operator console which version runs. The number was in `CMakeLists.txt` and `vcpkg.json` only.

**Decision:**

- The table `iam.product_version` (database `operator_iam`) holds the version, whether it is released or in development, and when it was installed. The newest row is the one that runs; the older ones are the history.
- **The installation writes it, no program knows it.** `deploy/db/product.json` is the version of the files; `scripts/db/migrate.py` records it at each start of the lab and at each Helm install or upgrade, after all databases are ready, and only when it differs from the newest row. A return to an older version (from v0.6.0 on) adds a row too.
- `GET /api/version` of the console's server reads the table. It needs no sign-in, because the sign-in page shows it; the terminal needs an operator certificate as for every page. The console's login may only read the table.
- The version is at the top of every screen and under the sign-in button; the pointer on it shows when it was installed. If it cannot be read, the screen says "Version unknown" and not an old number.
- A test fails when a released `product.json` and the build's number differ.

**Not done.**

- The table says what the installation brought, not what each program is. A container of an older image that still runs is not noticed.
- The sign-in page of Keycloak is its own product and does not show it.

**Rejected alternatives.** *A number compiled into the console*: the user wants it as data; it also says only which console it is. *A migration for each release*: a migration runs once, so a return to an older version would still show the newer number.

**Verified** (2027-01-01): `test_migrate.py`; on a real PostgreSQL 16 the same version twice, a release, and a return to an older one; `BffSecurity.EveryScreenCanSayWhichVersionIsInstalled`; `render_smoke.py` on the sign-in page and the console. Not tried: a Helm installation, the whole Compose lab.
