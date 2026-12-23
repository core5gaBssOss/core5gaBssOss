## ADR-0846: The UPF holds a session to its uplink and downlink Session-AMBR

**Date:** 2026-12-22. **Status:** Proposed.

**Context.** TS 23.501 5.7.1.8: "UL and DL Session-AMBR (see clause 5.7.2.6) shall be enforced by the
UPF". The SMF already sent both rates in the session QER's Maximum Bitrate (TS 29.244 8.2.8) and changes
them in the session when a spending limit is reached (ADR-0328, ADR-0833). The UPF kept the uplink rate only
and applied it only in the XDP program. The userspace N3 uplink (ADR-0647) and the whole downlink (ADR-0645)
had no limit, so a throttled subscriber still downloaded at full speed.

**Decision.**

1. `nfs/upf/src/rate_limiter.hpp`: a token bucket per session and direction, used by both userspace packet
   paths. It holds one second at the configured rate, as the XDP program's does, and at least one 1500-octet
   packet. A rate of 0 is no limit, as before.
2. Create QER sets both rates. Update QER changes them at once: what was left in the bucket is cut to what
   the new rate allows, so a throttled session does not go on at its old speed.
3. A packet over the limit is dropped before it is forwarded, intercepted or counted, as at a closed gate.
4. A service data flow with a QER of its own (IMS voice media) is outside the limit: "The Session-AMBR is not
   applicable to GBR QoS Flows" (TS 23.501 5.7.2.6).

**Disclosed.**

- The exemption follows the QER, not the 5QI: a non-GBR flow with a QER of its own is not limited either. The
  SMF would have to name the session QER in that flow's PDRs as well.
- A flow's own Maximum Bitrate and any Guaranteed Bitrate are still not enforced.
- The XDP program still limits the uplink before voice is told apart, on the lab's veth path only. A gNB's
  traffic (UERANSIM) takes the userspace path.
- One bucket second is our choice. TS 23.501 calls the averaging window standardized without giving its value.
- The UE and the gNB are not told of a new Session-AMBR in the session (TS 23.502 4.3.3.2); the UPF drops.

**Verified (2026-12-22, local build of this branch).** `upf_datapath_internal_tests` 67 of 67, among them
`HoldsEachThrottlingLevelInBothDirectionsAndChangesInTheSession`: 100, 10, 1 and again 100 Mbps, each with
twice the rate offered, pass 97 to 112 percent of the rate over 10 simulated seconds. Not tested: real packets
through the TUN device, and the CPU cost with many sessions. The TESTMASTER throttling test measures both.

**Rejected alternatives.**

- *Limit in the XDP program only:* it never sees the downlink, nor G-PDUs with extension headers.
- *Linux traffic control on the TUN device:* one class per session and a call to the kernel for each change.
- *Queue instead of drop:* needs memory per session and adds delay; the specification asks for a limit.
