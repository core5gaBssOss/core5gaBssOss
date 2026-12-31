## ADR-1036: P-CSCF addresses and limits of the SMF follow the settings

**Date:** 2026-12-31. **Status:** Accepted (point 9 of ADR-1024), third step after ADR-1029 and ADR-1035.

**Context.** When a P-CSCF fails, or too many phones come at once, an operator changes the SMF. A restart at that moment makes it worse.

**Decision:** the SMF takes these while it runs:

- **`pcscf`**: a session that starts gets the addresses there are now.
- **`congestion_control`**: other limits count from now on. For a DNN and slice that had a limit before, the sessions of the present minute count on, so a change does not open the door for a moment.
- **`quota_threshold_percent`**: how much of a grant is used when the next one is asked for, from the next grant on. The grant itself stays the limit of what a phone can use.

**Rejected alternatives.**

- *Telling running sessions the new P-CSCF.* P-CSCF restoration (TS 23.501 5.16.3.9) is work of its own.

**Limits.**

- A phone with an IMS session keeps the P-CSCF that it has, until it makes a new session.
- The other settings of the SMF still need a restart or came later: DNS servers and edge sites with ADR-1037; address pools and slices still wait.

**Verified.** `SmfCongestion.OtherLimitsAreTakenAndTheMinuteGoesOn`. `scripts/test/node-config-cluster.py` passes 51 of 51: a running SMF takes the addresses and the threshold.
