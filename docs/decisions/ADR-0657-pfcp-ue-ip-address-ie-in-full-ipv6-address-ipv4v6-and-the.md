## ADR-0657: PFCP UE IP Address IE in full: IPv6 address, IPv4v6 and the prefix delegation and prefix length octets

**Date:** 2026-12-02. **Status:** Proposed.

**Context.** ADR-0655 (SMF PDU session types IPv6 and IPv4v6, #112) allocates a /64 per IPv6 session.
It could not tell the UPF, because `libs/pfcp-core` encoded the TS 29.244 8.2.62 UE IP Address IE
for IPv4 only (ADR-0525). The user-approved IPv6 scope (2026-12-02) includes "the PFCP UE IP
Address IE with the IPv6 prefix", and ADR-0655 moved that part here. `libs/pfcp-core` is
`area/platform`, so the library change is its own PR and the SMF and UPF use it in later `area/core`
PRs.

Spec read: TS 29.244 V19.6.0 8.2.62 (Figure 8.2.62-1 and the octet 5 flag rules) and 5.14
(`specs/3gpp/29244-j60.docx`).

**Decision:**

- `pfcp_core::UeIpAddress` with `encode_ue_ip_address` and `decode_ue_ip_address` covers the whole
  IE:
  - the flags V6, V4, S/D, IPv6D, CHV4, CHV6 and IP6PL;
  - then the IPv4 address, the IPv6 address, the IPv6 Prefix Delegation Bits octet and the IPv6
    Prefix Length octet, in the figure's order.
- Without IPv6D and IP6PL, "the UP function shall consider IPv6 prefix is default /64" (bit 4).
  So an SMF that allocates /64s (ADR-0655) sends V6 and the prefix, with the interface identifier
  part zero. The UP function "shall only use the IPv6 prefix part" when matching.
- **Rules of 8.2.62 enforced both ways.** Encoding returns empty and decoding returns nullopt for:
  - V4 with CHV4, or V6 with CHV6;
  - IPv6D or IP6PL without V6 or CHV6;
  - IP6PL together with IPv6D.

  A decode also fails when the value is shorter than its flags announce.
- The IPv4 functions of ADR-0525 are kept unchanged for their callers, the SMF's downlink rule and
  the UPF's downlink.

**Verification.** `tests/conformance/test_pfcp_core.cpp` has three new `PfcpUeIpAddress.*` tests:
- the IPv4v6 octets: flags 0x07, IPv4 first, then the IPv6 prefix, with the IPv4 decoder still
  reading the same IE;
- an IPv6-only IE;
- the IPv6D and IP6PL octets, CHV6;
- every forbidden flag combination and short values.

All 63 tests in that file passed locally, built with `-Wall -Wextra -Wconversion` and no warnings.

**Disclosed, not implemented.**

- **No caller yet.** The SMF still sends the IPv4 UE IP Address, or none for an IPv6-only session
  (ADR-0655). The UPF does not read the IPv6 address, and its datapath forwards IPv4 only. Both are
  the next `area/core` PR.
- **Not used by this stack.** The IPv6 Prefix Delegation Bits and IPv6 Prefix Length octets are
  encoded and decoded, but nothing here uses them: no DHCPv6 prefix delegation, no IP6PL feature
  negotiation (8.2.25). Neither are CHV4/CHV6, since UE IP allocation by the UP function is not
  built.

**Rejected alternatives.**

- *An IPv6-only twin of the IPv4 functions.* An IPv4v6 session needs both addresses in one IE, in
  a fixed order. One struct over the whole IE avoids a third variant later.
- *Lenient decoding of contradictory flags.* 8.2.62 says, for example, that with V6 "the CHV6 bit
  shall not be set". Accepting both leaves the receiver to guess which one was meant.
