## ADR-1038: Slices of the NSSF and the AMF follow the settings

**Date:** 2026-12-31. **Status:** Accepted (point 9 of ADR-1024), fifth step after ADR-1029, ADR-1035, ADR-1036 and ADR-1037.

**Context.** A slice manager can already open and close slices while the NSSF and the AMF run (TS 28.541, ADR-0935). An operator at the screens could not: the same change waited for a restart.

**Decision:**

- **The NSSF** takes `network_slices`, `slice_mappings` and `slice_restrictions`, all three or none.
- **The AMF** takes `supported_slices`. It does then what it does for a slice manager: it tells the base stations with an AMF CONFIGURATION UPDATE and reports to the NSSF.

The last change counts, from the manager or from the settings. A restart takes the settings.

**Rejected alternatives.**

- *Writing a slice manager's change into the settings store.* Then a manager could change what an operator approved without a name in the history. The two stay apart.

**Limits.**

- The phones that are registered keep their allowed slices until they register again, as with a slice manager.
- The settings of the two functions are changed one after the other: nothing opens a slice in all functions at once.
- The slices in the SMF's NRF profile (`served_slices`) still need a restart of the SMF.

**Verified.** `scripts/test/node-config-cluster.py`: a running NSSF selects a slice that was opened and refuses one that was closed; a running AMF takes the slice, and refuses one that is none. That AMF had no base station; the update to base stations is the one of ADR-0935.
