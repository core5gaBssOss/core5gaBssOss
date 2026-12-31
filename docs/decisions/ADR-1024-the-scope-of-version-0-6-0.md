## ADR-1024: The scope of version 0.6.0

**Date:** 2026-12-30. **Status:** Accepted (user, 2026-12-30: all 12 points in v0.6.0). Nothing of it is built.

**Context.** v0.5.0 is closed for new scope. These points were open, and the user chose all of them for the version after it.

**Decision:**

| # | Change | Size, or what it needs first |
|---|---|---|
| 1 | Edge and application enablers (ADR-0544) | 126 API files |
| 2 | Operations and media APIs (ADR-0547) | 73 API files |
| 3 | ProSe, broadcast (5MBS), personal IoT networks (ADR-0546) | 21 API files |
| 4 | IMS, HSS, GBA and messaging (ADR-0545), SMS over IMS (IP-SM-GW) | 14 API files |
| 5 | The remaining NWDAF analytics | 7 of 23 |
| 6 | Sensing (ISAC) | Release 19 has no architecture for it (ADR-0984): first look whether a later release has one |
| 7 | VAE_VRUZoneManagement and VAE_FileDistribution (ADR-0542) | the zone message does not say whether someone enters or leaves: a decision of the user |
| 8 | Prepaid charging over CAP: SMS and data, a test with a real switch | a switch to test with |
| 9 | Settings that take effect without a restart (ADR-1022) | |
| 10 | What is left of ADR-1023: `provisioning` asks the owners of the data, more copies of the charging records | |
| 11 | An installation in a real Kubernetes cluster | |
| 12 | A security test by someone from outside | the user orders it |

Each new network function starts with its list of procedures for the user to approve. The rules for each release stay (`docs/RELEASING.md`): new products with a test for each capability, and the load run before the tag.

**Order.** 9 and 11 first, because an operator needs them most, then 1, the largest gap.
