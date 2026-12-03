## ADR-0655: SMF PDU session types IPv6 and IPv4v6: type selection, /64 prefix pool and the NAS PDU address

**Date:** 2026-12-02. **Status:** Proposed.

**Context.** ADR-0572 v0.3.0 item 2 asks for SMF PDU session types IPv6 and IPv4v6 with IPv6
address management (TS 23.501 5.8.2.2), and for `ipv6Addresses` in every NF profile. The SMF built
IPv4 sessions only:
- It never read the requested PDU session type from the NAS message.
- It sent IPV4 to the PCF as a fixed default.
- Its Accept always said "IPv4".

The user approved this track on 2026-12-02 with this scope:
- TS 23.501 5.8.2.2, PDU session types IPv6 and IPv4v6.
- A /64 prefix pool.
- The PDU address IE with the interface identifier in NAS.
- The PFCP UE IP Address IE with the IPv6 prefix.
- Router Advertisement through the UPF is not built, and disclosed.

Specs read: TS 23.501 V19.8.0 5.8.2.2.1 and 5.8.2.2.3, and TS 24.501 V19.8.0 6.4.1.3, 8.3.1.1,
8.3.2.1, 9.11.4.10 and 9.11.4.11 (`specs/3gpp`).

**Decision:** this PR is the first slice: SMF control plane only, IPv6 off unless configured.

- **Request** (`nas_5gsm_codec`). The PDU session type IE (IEI 9-, TV 1) is decoded. In Table
  8.3.1.1.1 it is the first optional IE, right after the mandatory 2-octet Integrity protection
  maximum data rate.
- **Selection** (`pdu_session_type.hpp`). The type is selected on the DNN's pools (TS 23.501
  5.8.2.2.1, TS 24.501 6.4.1.3):

  | Requested | DNN serves | Result |
  |---|---|---|
  | IPv4v6 | both | IPv4v6 |
  | IPv4v6 | one version | that version, with 5GSM cause #50 or #51 in the Accept |
  | IPv4 or IPv6 | that version | the requested type |
  | IPv4 or IPv6 | only the other version | reject, #51 or #50 |
  | no IE | — | the DNN's type, IPv4 first |
  | Unstructured, Ethernet or reserved | — | reject, #28 "unknown PDU session type" |

  A DNN with no pool for the selected version fails allocation with #26, as before.
- **Prefix pool** (`ue_ip_pool`). The optional `ue_ipv6_prefix_pools` (DNN → "prefix/len", len
  16..64) is cut into /64s. The lowest free one is allocated, as 5.8.2.2.1 b) requires a /64.
  - The interface identifier for the UE's link-local address (5.8.2.2.3) is the /64's index plus
    one, so it is never zero.
  - The prefix is released with the session (context key `ueIpv6Prefix`) and on every early
    return.
- **PCF.** It receives the selected `pduSessionType`, plus `ipv6AddressPrefix` next to
  `ipv4Address`.
- **Accept.** It carries the Selected PDU session type and, when narrowed, the 5GSM cause (IEI 0x59,
  TV 2, before the PDU address in Table 8.3.2.1.1 order). The PDU address IE (9.11.4.10) is one of:
  - IPv4: the address, length 5;
  - IPv6: the 8-octet interface identifier, length 9;
  - IPv4v6: interface identifier then IPv4, length 13.
- **Config.** `config/smf.json` is not changed, so no DNN serves IPv6 until an operator adds
  `ue_ipv6_prefix_pools`, and the shipped behaviour is unchanged: UERANSIM requests IPv4 and gets
  IPv4. This keeps the PR in one area; switching IPv6 on in the shipped configs is a follow-up
  config PR, as ADR-0649 did for the NSACF collection.

**Verification.**

- `tests/conformance/test_smf_pdu_session_type.cpp` has five `SmfPduSessionType.*` tests. They
  cover:
  - the requested type decode, including an SSC mode IE that is not taken for a type;
  - IPv4v6 narrowing with #50/#51;
  - single-version rejects, #28 and the default;
  - the /64 pool: allocation, interface identifier, exhaustion, release, parse and config errors;
  - the Accept octets for IPv4v6, and for IPv6 with #51.

  They passed locally together with the existing `NasFiveGsmCodec.*` and `SmfUeIpPool.*` tests (16
  of 16), built with `-Wall -Wextra -Wconversion` in a standalone binary.
- `nfs/smf/src/main.cpp` was syntax-checked against the build's compile database.
- No end-to-end IPv6 session was run. The lab UE (UERANSIM) requests IPv4 only, so the IPv6 paths
  are covered by the unit tests above.

**Disclosed, not implemented.**

- **No usable IPv6 user plane yet.**
  - The SMF sends no Router Advertisement (5.8.2.2.3), so a UE learns its link-local interface
    identifier but not the prefix.
  - The PFCP UE IP Address IE carries no IPv6 prefix. An IPv6-only session sends no UE IP Address
    IE, and an IPv4v6 session sends the IPv4 one.
  - The UPF's userspace downlink and uplink handle IPv4 only.

  These are the next slices; the approved scope's PFCP IPv6 IE moves to the PFCP and UPF PR,
  because it needs `libs/pfcp-core` and `nfs/upf`.
- **`ipv6Addresses` in NF profiles** (the second half of item 2) is not in this PR.
- **Selection inputs.** The subscription's allowed PDU session types (UDM `dnnConfigurations`) are
  not read; selection uses the DNN configuration only. Static IPv6 prefixes, DHCPv6 prefix
  delegation, multi-homing and the SMF's link-local address (SI6LLA, W-AGF only) are not built.
- **CHF and LI** records still carry the IPv4 address only.

**Rejected alternatives.**

- *Always accept IPv4v6 as IPv4.* That ignores the requested type, which TS 24.501 6.4.1.3 requires
  the SMF to act on. It is also the behaviour this ADR replaces.
- *A random interface identifier.* The SMF must provide one so the UE's link-local address does
  not collide with the UPF's or the SMF's (5.8.2.2.3). The pool index is deterministic, unique per
  live session, and never zero.
- *Switching IPv6 on in `config/smf.json` here.* That would regenerate the lab, Helm and GUI-schema
  copies and make the PR cross-area. With no Router Advertisement and no UPF IPv6 path, it would
  also only hand UEs a prefix they cannot use.
