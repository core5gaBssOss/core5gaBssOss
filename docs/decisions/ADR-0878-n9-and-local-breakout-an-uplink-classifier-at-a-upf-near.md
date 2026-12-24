## ADR-0878: N9 and local breakout: an uplink classifier at a UPF near the gNB (SLI-03)

**Date:** 2026-12-24. **Status:** Accepted. Closes gap SLI-03 of ADR-0860. Builds on ADR-0745 and ADR-0872.

**Context.** A PDU session had one UPF, and all of its traffic left there. A server at the same site as the gNB was reached
through the central UPF. TS 23.501 5.6.4.2 has the uplink classifier for this: a UPF near the gNB that sends chosen flows to a
local data network and the rest over N9 to the session's anchor UPF.

**Decision.**

- The PCF says which traffic leaves where. A PCC rule in `dnn_policy_decisions` names a `traffContDecs` entry with `refTcData`,
  and that entry has `routeToLocs` with a DNAI (TS 29.512). A UPF has its DNAIs in `served_slices[].dnais`, which goes to the
  NRF as `dnaiList` of its `DnnUpfInfoItem` (TS 29.510).
- At the establishment of a session the SMF chooses the anchor as before (ADR-0872), then a UPF that serves the DNAI for the
  same slice, DNN and area. That one becomes uplink classifier and local anchor in one UPF, which NOTE 3 of 5.6.4.2 allows.
  The gNB's tunnel ends there, and the anchor has it as its peer in the place of the gNB (TS 23.502 4.3.5.4).
- No such UPF, the same UPF, or one that refuses: the session has one UPF and all traffic leaves at the anchor.
- Each flow is counted once. The classifier has usage rules only for the flows that leave there, the anchor for the rest.
  Each usage container names the UPF that counted it.
- The Session-AMBR is enforced at the classifier, which sees all traffic, and also at the anchor (TS 23.501 5.7.1.8), at the
  establishment and when the PCF changes it.
- An idle UE is buffered for at the classifier, also for packets from N9, so the anchor knows nothing of it.
- When either UPF is lost the SMF releases the session with the last figures it has. The UE sets it up again, without the
  classifier when it was that one.
- The UPF now also reports the usage of a session whose flows have usage rules but which has none itself. Before, that usage was
  measured and never reported. No session had been set up like that until now.

**Rejected alternatives.**

- Classifier and local anchor in two UPFs: a third N4 session for a case that one UPF covers.
- An IPv6 multi-homed session (5.6.4.3): needs a UE with two prefixes, and IPv6 at the UPF.
- Usage rules at the anchor for all traffic: it does not see the local flows.
- The DNAI in the SMF's configuration: the PCF decides on traffic, and the UPF knows where it is.

**Not done (disclosed).**

- The classifier is put in at the establishment only. It is not added, moved or taken out later (TS 23.502 4.3.5.5 to 4.3.5.7),
  so a UE that moves to another site keeps the one it has. Application functions are not told of it.
- One classifier per session, for one DNAI, and IPv4 only.
- A flow that the PCF adds or changes during the session leaves at the anchor.
- `routeInfo` and `routeProfId` are read and not used. The route from the local UPF to its data network is the operator's.
- With one rating group for local and central flows, both UPFs get the whole grant and the usage names the local UPF.
- Lawful interception of content is asked for at the classifier only. Usage exposure sees the traffic of that UPF only.
- Downlink packets that the anchor counted and the classifier drops, because both paths together exceed the Session-AMBR, are
  charged. The NOTE in TS 23.501 5.7.1.8 names this effect.
- There are no TS 28.552 counters for N9, and the XDP path sends QFI 0 on it.
- Traffic between two different UPF products on N9 was not tried, nor a handover with a classifier, nor two hosts.

**Verified.** `scripts/test/breakout-in-containers.sh` with a UERANSIM phone, two UPFs and a server behind each:

- Both servers are reached at the same time in both directions. Each server's own count of the phone's octets is equal to the
  figure of its UPF (8,882,496 and 8,873,551 octets), and the Release record has the sum (17,756,047).
- An idle phone is woken from both sides without a lost packet.
- After a policy notification with 10 Mbit/s, 20 Mbit/s offered over both paths give 9,771 kbit/s up and 9,769 down (payload).
- With the local UPF stopped the phone has a session again after 8.8 s and 24.9 s in two runs, the second on a busy host.

`tests/integration/test_uplink_classifier.cpp` (6) gives the SMF's rules to the UPF's own code. Also `SmfUpfPool`,
`ChargingSessions` and `PcfDnnPolicy`: 922 conformance and 242 integration tests pass, `upf-datapath-in-container.sh`, and
`idle-phone`, `upfs`, `lifecycle`, `slices`, `restarts` and `credentials` `-in-containers.sh`. Before the change to the usage
report of a session without a usage rule of its own, the breakout test failed: the local flow was missing in the bill.
