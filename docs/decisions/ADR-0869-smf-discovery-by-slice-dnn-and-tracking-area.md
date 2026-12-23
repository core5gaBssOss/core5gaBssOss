## ADR-0869: SMF discovery by slice DNN and tracking area

**Date:** 2026-12-23. **Status:** Accepted. First step of gap SLI-01 of ADR-0860; the gap stays open.

**Context.** The AMF uses one configured SMF for every session. To choose one (TS 23.502 4.3.2.2.3.2) it must ask the NRF for
an SMF by S-NSSAI and DNN. The NRF filtered on the NF type only, and the SMF registered no slice, no service and no port.

**Decision.**

- NRF: `SearchNFInstances` applies `snssais`, `dnn` and `tai` (TS 29.510 table 6.2.3.2.3.1-1). For an SMF or UPF the slice
  and the DNN must be in the same item of its `smfInfo` or `upfInfo`. The answer's `sNssais` holds only the slices
  asked for. An NF that states nothing serves any. A parameter of the wrong JSON type gets 400.
- SMF: it registers its services with address and port, and the slices and DNNs of the new setting `served_slices`
  (operator screen of the SMF, reference point N11). Empty, the default: found for any slice and DNN, as before.

**Consequence.** The NRF gives a token only for a service that the target NF type lists (ADR-0499). A token
for another NF's service with `targetNfType=SMF` was granted before and is refused now; one test did that.

**Not done (disclosed).** The AMF does not use this yet: next step. The SMF does not refuse a slice outside
`served_slices`. The UPF registers no slices (SLI-02). Other search parameters, such as `service-names`, `nsi-list` and
`smf-serving-area`, are still ignored. An Operator Identifier in a profile's DNN is not interpreted.

**Verified (2026-12-23).** `NrfDiscoveryFilter` (2 tests, one with the profile the SMF really builds), and the
NRF and SMF integration tests with the real processes.

**Rejected alternative.** A table of slices and SMF addresses in the AMF: a second place to keep correct, and no help
when an SMF is gone.
