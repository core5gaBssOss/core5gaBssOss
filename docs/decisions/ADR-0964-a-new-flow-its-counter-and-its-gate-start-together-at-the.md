## ADR-0964: A new flow, its counter and its gate start together at the UPF

**Date:** 2026-12-29. **Status:** Accepted. For v0.4.0.

**Context.** The phone test of traffic influence (`influence-in-containers.sh`) failed for the second time since ADR-0878: one packet of 1,028 octets
among 48,000 had reached the other side and was on no bill. The UPF installed the new rules of a PFCP request one after the other: the PDRs of a
service data flow, then their QERs, then their URRs. The threads that forward packets could use a PDR in between. Such a packet had no URR of its own
and went to the session's. At a UPF near the phone (N9, ADR-0878) the session has none, so the packet was forwarded uncounted. At any other UPF it was
counted for the session's service and not for the flow's. For the same moment a closed gate or a bit rate of the QER did not hold.

**Decision:** `sdf::Classifier::install()` puts the PDRs, QERs and URRs of one request in place under one lock, so a packet finds none of them or all.
`install_sdf_pdrs()` collects them first.

**Verified (2026-12-29).** `UpfSdf.APacketNeverFindsAFlowWithoutItsUrrAndGate`: a thread classifies packets while a flow comes and goes 20,000 times. With the
order of before, about 120,000 packets found a rule without its URR; now none.
The phone test failed this way in 2 of its 29 kept runs; after the change 6 of 6 runs have the bill equal to what the servers saw. By that rate 6 good runs alone prove little,
the first test does.

**Rejected alternatives.** URRs and QERs first, then the PDRs, each under its own lock: it closes this gap too, but the next change of the order would
open it again. Drop each packet whose rule names a URR that the classifier does not have: a PDR may name the session's own URR, which is kept elsewhere.
