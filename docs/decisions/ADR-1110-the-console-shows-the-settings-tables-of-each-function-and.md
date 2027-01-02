## ADR-1110: The console shows the settings tables of each function and what a subscriber has in the UDR

**Date:** 2027-01-02. **Status:** Accepted (requested by the user: "I checked no GUI database").

**Context.** The settings of all functions are in PostgreSQL since ADR-1053, but the **Databases** page of a function showed only the databases that it opens itself. For most functions it was empty. And nobody could see on the console what a subscriber has in the UDR.

**Decision.**

- Each function's **Databases** page has a second database, `settings`, with the tables of this function only: structure, sizes, load, as in ADR-1068. No row is shown there; the values are on the settings pages.
- **Customers, Subscriber data**: slices, data networks, speeds, barring and SMS of one subscriber, read from the UDR through `bss/provisioning`. It says whether there are SIM keys, never the keys. Permission `subscriber_data:read`, role `back_office_agent`; each look is in the audit trail.

**Rejected alternative.** *Let the console read the UDR's database.* Then two programs would have to know its tables, and a mistake in the console could show keys.

**Limits.** The screen only reads. A subscriber changes with their product, under **Onboarding**.

**Verified.** 2027-01-02: `oam_gui_bff_security_tests` (`Console.ShowsTheSettingsTablesOfAFunctionOnItsOwnPageOnly`, the consent test with the subscriber calls), `render_smoke.py`.
