## ADR-0935: Slice subnets of the 5G core are ordered over a management interface

**Date:** 2026-12-27. **Status:** Accepted. First part of ADR-0795 (its steps 1, 3 and 4 for the 5G core). The user asked for every gap of the
outside review in v0.4.0; the review asked where the slice life-cycle functions (CSMF, NSMF) are. The NSMF and CSMF roles are ADR-0936.

**Context.** A slice existed because somebody wrote it in the configuration of the NSSF, the NSACF and every AMF, and restarted them.

**Decision.**

- **`nfs/nssms`** is the producer of TS 28.531 network slice subnet provisioning (NSSMS_P, "NSSMF"). A consumer orders a `SliceProfile`
  (`TS28531_NSSProvMnS.yaml`), or works on the managed objects of TS 28.541 with the provisioning service of TS 28.532 (`TS28532_ProvMnS.yaml`):
  allocation (7.3), release (7.5), change (7.7, 7.8), feasibility check with reservation (7.14), lock and unlock (7.20, 7.21), and notifications of
  created, changed and deleted objects (TS 28.532 11.1.1). The state is in Valkey.
- **What it does.** The S-NSSAI goes to the NSSF, then the NSACF with its limits of UEs and PDU sessions, then the AMFs. First it looks at all of
  them: an S-NSSAI that somebody configured there by hand is never touched, and the order fails. It looks again every `reapply_seconds`, so a
  function that restarted gets its slices back.
- **The functions** take the change over the same service, as objects `NssfFunction`, `NsacfFunction` and `AmfFunction` (TS 28.541 5.3), and use it at
  once. The AMF tells its base stations with an AMF CONFIGURATION UPDATE (TS 38.413 8.7.3).
- **Shared code** is `libs/mns-core`: names, the provisioning service, the object store, the life of a slice. ADR-0936 uses it again.
- **Who may do it**: names in the client certificate, a setting (TS 33.501 15.4, option 2). These are no NF services, so there is no NRF and no token.
- The code generator no longer declares an array type in a cycle of schemas as a struct (`VsDataContainer-Multiple` in `TS28623_GenericNrm.yaml`).
  The generated SBI code stays the same, byte for byte.

**Verified** on 2026-12-27. `slice_management_tests` (12). With real NFs, `slice_management_integration_tests` (2):
`APhoneUsesASliceFromItsOrderToItsEnd` (a phone is refused with cause 62, the slice is ordered, the test gNB is told, the phone is registered, the
manager restarts, the slice ends, the phone is refused) and `TheRulesOfTheProvisioningService`.

**Not done (disclosed).**

- Only the 5G core: there is no manager for the radio or the transport network, so their parts of a profile are refused.
- The SMF and the UPF are not managed. As shipped the SMF serves every slice; one with `served_slices` must be configured by hand.
- Latency, throughput and areas are compared with what the operator declares in `capabilities`. Nothing measures or enforces them.
- Any other requirement in a profile is refused. `maxNumberOfPDUSessions` needs `maxNumberofUEs`.
- An order is answered when it is accepted. How far it is stands in the controller object.
- Not in the provisioning service: Jex filters, `fields`, `dataNodeSelector`, the 3GPP patch formats, `notificationFilter`. Not in a feasibility job:
  `recommendationRequest`, `feasibilityTimeWindow`.
- An AMF CONFIGURATION UPDATE that a base station refuses is only logged. Phones that are registered on a slice that ends are not told.
- With a primary NSACF the limits still come from the primary.
- A finished process is `FINSHED` on the wire: `TS28623_GenericNrm.yaml` writes it so.
- Not tried with a phone simulator, nor on Kubernetes.

**Rejected alternatives.** Writing the configuration files and restarting the NFs: that ends every session. An own API between the manager and the
functions: TS 28.541 has the objects. Tokens from the NRF: `TS28532_ProvMnS.yaml` has no security scheme, and TS 33.501 15.4 leaves it to the operator.
