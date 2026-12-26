## ADR-0902: The TSCTSF finds its UDM and BSF at the NRF (N96)

**Date:** 2026-12-26. **Status:** Accepted. Reference point N96, step 8 of the N1 to N100 program.

**Context.** The TSCTSF registered at the NRF and never asked it for anything: the addresses of the UDM and the BSF were settings. The UDM
could not have been found either, since its profile did not list its services.

**The procedures**, TS 23.502 clause 4.17.4 and TS 29.510 clause 5.3.2.2 (Nnrf_NFDiscovery); TS 29.565 clause 5.3.2.2 for what the
TSCTSF asks the UDM and the BSF.

**Decision.**

- The settings `udm_base_url` and `bsf_base_url` of the TSCTSF are empty as shipped: the NRF names the producer. A URL there is used
  instead, without the NRF.
- Of several producers the one with the lowest priority value, then the lowest load, comes first. One that does not answer is passed over
  for the next. An answer of the NRF is used for its `validityPeriod`, one hour at most.
- The UDM lists its ten services with their versions in its profile. So the NRF gives tokens for these services only, and an SCP that
  discovers for others finds the UDM too.

**Verified** on 2026-12-26: one new unit test (order, suspended ones, other services); the existing end-to-end test of the TSCTSF now runs
with the shipped empty settings (the UDM and the BSF are found at the real NRF); the 90 UDM, TSCTSF and N29 integration tests.

**Not done (disclosed).**

- The BSF is not chosen by the UE's address range (`bsfInfo`), nor the UDM by its SUPI range or group (`udmInfo`).
- The TSCTSF does not subscribe to changes at the NRF, and does not discover AMFs or a PCF: the PCF comes from the BSF's binding.
- AUSF, AMF, NSSF, NEF, CHF and others still register without a list of services, so nobody can discover them by service.
- The change of the settings was not run in Compose or Helm.

**Rejected alternatives.** The settings as a reserve when the NRF names nobody: two sources of truth, and a wrong address stays unseen.
