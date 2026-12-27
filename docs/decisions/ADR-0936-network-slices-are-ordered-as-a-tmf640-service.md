## ADR-0936: Network slices are ordered as a TMF640 service

**Date:** 2026-12-27. **Status:** Accepted. Second part of ADR-0795 (its step 2), for the outside review's question about the slice life-cycle
functions, for v0.4.0.

**Context.** ADR-0935 can put a slice into the 5G core. A customer orders a network slice, not a slice subnet, and orders it from the business side.
"CSMF" and "NSMF" are common names: TS 28.530 V19.0.0 and TS 28.531 V19.2.0 do not use them, they name the services and their producers.

**Decision.**

- **`nfs/nsms`** is the producer of TS 28.531 network slice provisioning (NSMS_P, "NSMF"), on the code of ADR-0935 (`libs/mns-core`). A consumer orders a
  `ServiceProfile` (`TS28531_NSProvMnS.yaml`) or works on the objects `NetworkSlice`, `NetworkSliceController` and
  `FeasibilityCheckAndReservationJob`: allocation (7.2), release (7.4), change (7.6), feasibility, lock and unlock (7.18, 7.19), notifications.
- **From slice to slice subnet.** Each ServiceProfile becomes one SliceProfile at `nfs/nssms`, a controller object with the same ID. The limits of UEs
  and PDU sessions, throughput and sharing go over as they are. From the latency, the part of radio and transport is taken off; the operator declares it
  in `radio_and_transport`. A requirement that nobody can promise is refused. Before it accepts an order, it asks `nssms` if it is feasible; a change is
  made there before it is accepted.
- **The customer's order ("CSMF")** is a TMF640 Service in `bss/provisioning`, with the `serviceSpecification.id` of the setting `network_slices`. Its
  characteristics are the attributes of the ServiceProfile under their own names, as in the approved rows A2 and B7 of
  `docs/PROVISIONING_MAPPING.md` (new rows C1 to C5). `active` puts the slice into the network, `inactive` takes it out, `feasibilityChecked` asks
  only, DELETE ends it. The answer waits for the network, at most `activation_seconds`; an order that fails or takes longer is taken back and is not
  stored. `supportingResource` names the `NetworkSlice`.

**Verified** on 2026-12-27. `NetworkSlices.*` (6). With real NFs, `NetworkSliceOrder.*` (2): a TMF640 order, the phone that was refused is registered, the
slice manager restarts, the slice is taken out and in, changed, refused when too big, ended; and orders that the network cannot do or not in time.

**Not done (disclosed).**

- The slice has a core part only. The radio's and the transport's part is a number that the operator declares; nothing orders or measures it.
- The operator chooses the S-NSSAI: the order must have `plmnInfoList`. The subscribers' data (`network_profiles`) must name the same S-NSSAI.
- An order comes in at TMF640. The product catalogue has no slice offering, and a slice has no price or bill of its own.
- Nothing can be reserved: the state `reserved` and `resourceReservation` are refused.
- A locked slice gives its room at the core back, so another order can take it before it is unlocked.
- After a crash between the network and the database, a slice can be there without its Service. The operator sees it at `nsms` and deletes it there.
- Not tried with a phone simulator, nor on Kubernetes.

**Rejected alternatives.** One manager for both: TS 28.531 has two services, and an operator can have another vendor's for one of them. TMF664: it is not
built here, and approved row A7 has TMF640 for services of the network. An own order API: TMF640 has the states.
