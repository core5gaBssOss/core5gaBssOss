## ADR-0847: Every reference point is configured on the operator screens, at each of its nodes

**Date:** 2026-12-22. **Status:** Proposed.

**Context.** User-directed (2026-12-22, mandatory): "Datamodel should be available to configure all N1 Nx
protocols in each node using the operational screens ... example N28 needs CHF and PCF configuration in
throttling levels". The console (ADR-0425) could change `product-catalog` only. Nested settings had a shape
guessed from the sample values: the CHF's `policy_counters` was an empty list with unknown entries, and maps
such as the PCF's session rules were not shown at all.

**Decision.**

1. `docs/reference-points.json` names, for each built point, the settings of each node (`settings`) and what
   the screens still lack (`screen_gap`). `gen_reference_points.py` checks both against the schemas and the
   console's configuration, in CI. A built point without settings fails.
2. `overlay-nf-config.json` holds a reviewed model for the nested settings of these points, each with the
   source file that parses it. 3GPP types inside come from the YAML (`$yaml`).
3. The console and its backend check the same rules: ranges, patterns, allowed values, maps, and two rules
   between list entries that the CHF enforces when it starts (limits in rising order, no name used twice), so
   that an approved change does not stop a node from starting.
4. The form shows maps: entries can be added, edited and removed.
5. 24 more components can be changed: 25 with `product-catalog`. As before, each change needs a second
   person's approval and a restart of the node.
6. Lawful interception settings (`li_poi`) are shown but locked here, in the form and in the backend.
7. Credentials inside lists are masked. Before this the HSS subscribers' keys were shown.

**Disclosed.**

- 29 of the 31 built points are ready. N6: the UPF has no setting for its N6 device. N70: the HSS stays
  read-only, because its subscriber list holds SIM keys and an edit cannot carry a masked key back safely.
- The points that are not built on both sides get their settings when they are built.
- *Ready* means that the named settings can be changed, not that every option of the interface exists as a
  setting. The register lists them per point.
- An approved change is written to the console's own `config` folder. That is the node's file on a single host;
  in Compose and Helm it still has to be rolled out (ADR-0425).
- The CHF's statuses and the PCF's actions are not compared with each other: a status without an action
  changes no speed.
- The other nested settings (NWDAF, OAM, ...) keep their guessed, closed shape and say so on the screen.

**Verified (2026-12-22).** `oam_gui_bff_unit_tests` 15 of 15 (three of them new) and `oam_gui_bff_security_tests`
10 of 10 with PostgreSQL. In headless Chrome with a stand-in backend: two CHF spending levels and a PCF speed changed from
1 Kbps to 10 Mbps were submitted as entered, a session rule was added and removed, and the 13 interception fields
were locked. Not tested: the form together with the real backend and login, and a node restarted with a changed file.

**Rejected alternatives.**

- *A form written by hand per interface:* it drifts from the parser; ADR-0425 rejected it before.
- *Showing nested settings as JSON text:* no guidance and no check of a single field.
- *Changing a running node:* no node reads its file again (ADR-0425).
