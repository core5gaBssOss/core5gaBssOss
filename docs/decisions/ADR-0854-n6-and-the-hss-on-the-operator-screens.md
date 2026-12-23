## ADR-0854: N6 and the HSS on the operator screens

**Date:** 2026-12-23. **Status:** Proposed.

**Context.** The user's rule: every reference point can be configured at each of its nodes on the operator
screens (ADR-0847). Two built ones were open: N6 had no UPF setting, and the HSS (N70) was read-only without
a full data model.

**Decision.**

1. `config/upf.json` `n6`: `mtu` (1280 to 9000) and `ue_pools`, the UE address pools the UPF routes to its
   N6 device. The UPF checks them at start and stops on an unusable value; they go into `ip` commands, so
   nothing else is accepted. The pools must cover the SMF's `ue_ipv4_pools`.
2. The HSS and the onboarding component are editable, with a reviewed data model. What 3GPP defines comes
   from its YAML (`ImsProfileData`, `ScscfSelectionAssistanceInformation`, `UeContextInPgwData`).
3. SIM keys stay masked. The GUI server never put a stored secret back into a list, so saving the HSS
   configuration would have replaced every key with the mask. It now finds the entry by its identity (the
   IMSI), wherever it moved. A masked value without a stored one is refused.

4. The HSS announced its IMS identity ranges to the NRF with letters in `start` and `end`. TS 29.510
   `IdentityRange` allows digits only there, so `config/hss.json` now gives them as `pattern`.

**Not done (disclosed).** N6 has one device and one network for all DNNs; IPv6 pools, the device name and
source NAT are not settings (NAT stays in the container's entrypoint). The HSS reads its subscribers at start
only and keeps SQN changes in memory: a restart after an edit goes back to the SQN in the file.

**Verified.** `UpfN6Config` (3 tests, including shell characters) and the GUI server's unit tests: a masked SIM key stays with its own subscriber after entries move, and every editable component's file fits its schema. The two `ip` commands were not run: the tests have no TUN device.
