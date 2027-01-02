## ADR-1109: Applications send data through servers near the phone with SEALDD

**Date:** 2027-01-02. **Status:** Proposed: in work (step J of ADR-1024, approved by the user; it waits for ADR-1111 to ADR-1113).

**Context.** TS 23.433 has a server that moves the data of applications between phones and application servers near them, and measures it on the way (SEALDD, TS 29.548).

**Decision.** `nfs/sealdd`, rating group 39. Written so far and not in any build: the relay, its messages and the stores. The program itself, its deployment and its tests are still missing.

**Limits.** Nothing of this can be used yet.

**Verified.** Nothing yet.
