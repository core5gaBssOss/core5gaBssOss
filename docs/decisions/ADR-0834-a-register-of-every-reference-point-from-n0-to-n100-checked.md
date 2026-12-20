## ADR-0834: A register of every reference point from N0 to N100, checked against the code

**Date:** 2026-12-20. **Status:** Proposed.

**Context.** The user wants every applicable reference point from N0 to N100 built, with its state
visible in the README. Until now the diagrams showed which points Release 19 has, not which ones work
here. A check on 2026-12-20 found 20 points where one NF serves an API that its peer never calls. Four
of them belong to registration and session setup: N8, N10, N17 and N22.

**Decision:**

1. `docs/reference-points.json` lists the 84 points of the N0 to N100 diagram with their ends, protocol,
   specification, state, gaps and planned step. The numbers without a point are listed with the reason.
2. Three states: both sides built, one side only, already in pipeline.
3. Each state carries patterns. Evidence must be found in the code; for a missing side, its call must
   not be found, so building it fails the check until the state is updated.
4. `scripts/docs/gen_reference_points.py` checks this and writes `docs/REFERENCE_POINTS.md` and the
   README table. CI `lint` runs it with `--check`.
5. Missing points are built in this order: N8, N10, N17, N21, N22, N41 and N42 together with the voice
   and SMS work, then the others, roaming first.

`CLAUDE.md` listed N72 as never assigned; TS 23.228 V19.8.0 defines it (DCSF to HSS). Corrected.

**Not covered (disclosed).**

- The check proves that code exists, not that it conforms or covers every procedure.
- A point counts as built when the other end is outside the core (N33, N86).
- The points above N100 (N101 to N115) are not in this register.
- The protocol and specification columns come from the diagram. They were not compared again with each
  specification.

**Rejected alternatives.**

- Keeping the states by hand only: the completeness register drifted that way (ADR-0816).
- Marking a point built when one side serves it: that hid the missing UDM and NSSF calls.

**Verified.** `gen_reference_points.py --check` passes on this branch. With a call to `/nudm-sdm/v2`
added to the AMF it fails and names N8.
