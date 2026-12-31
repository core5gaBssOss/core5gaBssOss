## ADR-1055: Functions are reached by their names, and operators set their profile at the NRF

**Date:** 2026-12-31. **Status:** Accepted. First part of step 4 of ADR-1053.

**Context.** Two gaps met in the same place, the profile that a function registers at the NRF.

- TS 29.510 6.1.6.2.2 NOTE 1: a function with `https` services shall register its FQDN, and the FQDN shall be used for the target URI. Ours registered IP addresses only, and `service_api_root()` preferred an address to a name. A certificate has names, so a discovered function could not be reached. ADR-1040 put the fixed addresses of the Compose installation into the certificates; in Kubernetes a pod's address is not known beforehand.
- The NRF has long acted on who may find and use a function (`allowedNfTypes` and the like), on its sets and its serving scope, but no operator could set them. TS 28.541 has them in `ManagedNFProfile`, an attribute of nearly every function of its model.

**Decision.**

| Setting of each of the 48 functions that register | What it does |
|---|---|
| `advertised_fqdn` | the name that the function registers. It belongs to the installation, as `advertised_ipv4` does: the console shows it and does not change it. The SEPP has its own `fqdn` for this |
| `managedNFProfile` | the attributes of `ManagedNFProfile` that the NRF acts on, under the standard's names: `allowedNfTypes`, `allowedNfDomains`, `allowedPLMNs`, `allowedNSSAIs`, `nfSetIdList`, `servingScope`; and `nfInstanceName` |

- **One place:** `sbi_core::nrf::registered_profile()` adds both to every profile. An empty value says nothing.
- **Without a restart:** a change is registered at the next heart-beat, within 15 seconds. A value that is not understood is refused, and the console says why. A program does not start with one, so that a list of who may use it is never left out silently.
- **Reaching others:** the service's name, else the profile's, with the port of the end point; an address only when there is no name. All consumers use the same function now. Five of them had read only the address: the SMSF for the SMS-IWMSC, the SMF for UPF events, two in the NWDAF, the NSACF for its peers.
- **The PCF of a session:** the BSF gets `pcfFqdn` too, and P-CSCF, NEF and TSCTSF prefer it. In the Compose installation the PCF had told the BSF a name in `ipv4Address`; it is its address now.
- **Compose:** the name is the one that the certificates have had since ADR-1027, `<function>.5gc.mnc070.mcc999.3gppnetwork.org`, and the container answers to it.
- **Kubernetes:** the name of the function's Service, `<function>.<namespace>.svc.cluster.local`. `scripts/helm/install.sh` has it put into the certificates.

**Not done.**

- The other attributes of `ManagedNFProfile`. `locality`, `capacity` and `priority` wait until something chooses by them.
- Two replicas of a function in Kubernetes share the name of its Service, so a request for one of them can reach the other. This matters for functions that keep a session in memory, and for several UPFs in one chart. Each such function needs a name for each pod.
- Addresses told in other places, such as callback URIs, are as before.
- The example function `hello-nf` has no such settings.

**Rejected alternatives.** *Pod addresses in the certificates*: a new certificate at each start. *Turning off the check of the peer's name*: TS 33.501 13.1 wants it. *The 3GPP names in Kubernetes too*: the cluster's DNS would need a rule for them; an operator who has one sets `<FUNCTION>_ADVERTISED_FQDN`.

**Verified,** 31 December 2026:

- `test_nf_profile.cpp`, 6 tests: a name goes before an address and keeps the port, what is set is registered under the names of the NRF, a wrong value changes nothing.
- `test_nrf_heartbeat.cpp`, `WhatOperatorsSetOfTheProfileIsRegisteredWithoutARestart`: over HTTP/2 with a stand-in for the NRF.
- Tried in a complete Compose installation (31 December 2026, commit 15996746): all 49 functions were at the NRF with their names, two test phones worked, and `nfInstanceName` and `allowedNfTypes` of the EIR, changed on the running node, were at the NRF seconds later without a restart. Not tried yet: Kubernetes with the names.
