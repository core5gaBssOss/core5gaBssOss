## ADR-0977: A PCF is found by the V2X, A2X and ProSe support that it registers

**Date:** 2026-12-29. **Status:** Accepted. Goes into v0.5.0.

**Context.** The third increment of ADR-0540: an AMF with several PCFs must find one that has V2X policies. TS 29.510
V19 has the members for it in the `pcfInfo` and six query parameters. The NRF accepted the parameters and ignored them.

**Decision:**

- The NRF filters PCFs by `v2x-support-ind`, `a2x-support-ind`, `prose-support-ind` and by `v2x-capability`,
  `a2x-capability`, `prose-capability`. All capabilities asked for must be there. What a profile does not say is not
  supported, the default in the YAML. With `false` it finds those without the support (table 6.2.3.2.3.1-1).
- A value of the wrong type is a 400 with the name of the parameter.
- Our PCF registers V2X and A2X support, for LTE and NR, when it has an address for the UDM and the AMF.

**Limits.** Our AMF still uses the PCF of its configuration (`pcf_base_url`) and does not search one by its V2X support.
The A2X support is that of the policy for the UE; the part for the gNB (N2) is not built (ADR-0551).

**Rejected alternatives.** *Reading a missing `v2xCapability` as "both" when `v2xSupportInd` is true:* the YAML gives each
capability the default false, and a wrong PCF costs more than another search.

**Verified:** `NrfDiscoveryFilter.APcfIsFoundByItsV2xSupport` checks the filter with ten questions,
`V2xOverPc5.ThePcfIsFoundByItsSupport` asks the running NRF for the running PCF, with two wrong values refused.
