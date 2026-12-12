## ADR-0759: The UPF's PFCP sequence number wraps within its three octets

**Date:** 2026-12-12. **Status:** Accepted (maintainer-approved 2026-12-12: "Small fixes from v0.3.x").

**Context.** ADR-0758 found that the SMF's PFCP Sequence Number was an unwrapped 32-bit counter,
while the PFCP header carries only 3 octets (TS 29.244 V19.6.0 7.2.2.2, 7.2.2.3). From request 2^24
on, the SMF waited for a value no response could carry. Its disclosure named the same pattern in the
UPF: `nfs/upf/src/main.cpp` allocated the Sequence Number of every Sx Session Report Request with
`next_pfcp_sequence_number.fetch_add(1)` on a `std::atomic<std::uint32_t>`.
`pfcp_core::encode_header` writes only the low 24 bits, so after 2^24 reports the counter and the
wire value part ways. The wire value wraps on its own, to 0x000000, then 1, 2, ...

The UPF does not match Session Report Responses to its requests today: it neither awaits nor
retransmits them. So the drift breaks nothing in this tree. It would break the first time the UPF
pairs a response with its request (TS 29.244 6.4: the response copies the request's Sequence
Number), and the qualification runs send tens of millions of reports.

**Decision:** The UPF allocates its Sequence Number with `upf::allocate_pfcp_sequence_number`
(`nfs/upf/src/pfcp_sequence.hpp`, header-only). It is a compare-and-swap loop on the same atomic
that returns 1..0xFFFFFF and wraps from 0xFFFFFF to 1, the range ADR-0758 uses for the SMF. A
counter outside that range restarts at 1. The counter and the encoded value are now always equal,
and 0 is never sent.

**Rejected alternatives.**
- *Mask at the call site* (`fetch_add(1) & 0xFFFFFF`). This keeps the 32-bit counter running past
  2^24 and sends 0 once per wrap, so it doesn't match the SMF's 1..0xFFFFFF range.
- *Move the allocator into libs/pfcp-core and share it with the SMF.* The SMF's allocator lives in
  `PfcpPeer` (ADR-0758, PR #171, not yet merged when this was written). Sharing it would make this
  a cross-area change spanning two open PRs. It can be folded into pfcp-core later as its own change.
- *Leave it, since nothing matches responses.* This is the latent bug ADR-0758 disclosed, and the
  fix is local.

**Disclosed.**
- The UPF still neither awaits nor retransmits Session Report Requests (TS 29.244 6.4's T1/N1
  retransmission). That is unchanged by this ADR, and an unanswered report is simply lost.
- No end-to-end run has sent 2^24 reports through this code; the evidence is the unit test below.

**Verified.** `upf_pfcp_sequence_tests` (`tests/integration/test_upf_pfcp_sequence.cpp`), 5 tests:
`CountsUpFromOne`, `WrapsFromTheLargestThreeOctetValueToOne`, `AnOutOfRangeCounterRestartsAtOne`,
`TheEncodedHeaderCarriesTheAllocatedValue` (encode then decode through pfcp-core across the wrap),
and `ConcurrentCallersGetDistinctValuesAcrossTheWrap` (4 threads, 2,000 values). All 5 passed
locally with g++ `-Wconversion -Werror`. With the old `fetch_add(1)`, the wrap test gets 0x1000000
where it expects 1, and the encode test gets 0 on the wire. `nfs/upf/src/main.cpp` passes a
syntax-only compile with `-Wconversion`. CI results go in the PR.
