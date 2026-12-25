## ADR-0887: Our own N3IWF and TNGF in C++

**Date:** 2026-12-24. **Status:** Accepted. Amends ADR-0550 and ADR-0884, which rejected an own N3IWF.

**Context.** Phones on Wi-Fi needed another vendor's gateway. The user wants the project to have its own, in v0.4.0.

**Decision.** Two programs, `n3iwf` (untrusted access) and `tngf` (trusted Wi-Fi), on one shared library. Guide:
[`docs/operations/non-3gpp-access.md`](../operations/non-3gpp-access.md).

- **`libs/ike-core`**: IKEv2 messages and keys, EAP-5G, GRE and the QoS notification (RFC 7296, TS 24.502 clause 9). No sockets.
- **`libs/non3gpp-gateway`**: what a gateway does, as a state machine that one thread calls and that knows no sockets
  (TS 24.502 clause 7), and beside it NGAP, RADIUS, the kernel's IPsec and the user plane.
- **The kernel encrypts.** SAs and policies are set over netlink, without calling other programs. Every pair of SAs has its own
  number, and a packet is taken only from the SA that belongs to its addresses, so no phone can send as another one.
  Unencrypted packets to the inner addresses are dropped.
- **Each PDU session number has its own inner address** at the gateway, sent as UP_IP4_ADDRESS. So the kernel finds the right
  SA for a downlink packet, without marks and without an interface per phone.
- **One child SA for a PDU session**, with all its flows (TS 24.502 7.5.1 leaves the number to the gateway). In trusted access
  it carries the demands of the flow with the highest priority.
- **Only the algorithms of TS 33.210 by default**: AES-GCM, SHA-2, groups 19 and 20; in trusted access NULL encryption with
  integrity, as TS 33.501 7A.2.1 has it. Older ones have to be set by name.
- **The phone proves the key before it gets anything.** Before that it costs an entry in a limited table, and from
  `cookie_threshold` half-open connections on a cookie comes first (RFC 7296 2.6).
- **A phone that does not answer is given up** (`liveness_seconds`, then `retransmissions`): the AMF is asked for the release.
  Traffic counts as a sign of life.
- **The TNGF finds the phone by IDi and key.** IDi may be the NAI of TS 24.502 7.3A.3.1 or the identity's octets, as
  free5GC's phone sends it. With two phones of one identity, the key decides.
- **Two settings for phones built on the Linux kernel**, both off: `narrow_traffic_selectors` and `gre_protocol_type`. TS 24.502
  7.5.2 wants selectors for all packets and 9.3.3 a protocol type of zero; free5GC's phone cannot take either.
- Neither program has a service-based interface, so neither registers at the NRF.

**Rejected alternatives.**

- strongSwan for IKE: EAP-5G and the 3GPP notifications would be a plugin in its process and under its licence (GPL).
- An `ip xfrm` command for each change: slow, needs a shell in the image, and puts keys on command lines.
- An XFRM interface or mark for each phone: thousands of interfaces, or marks that a packet from GTP-U has to be given.
- ESP in our own process: more work for less speed.

**Not done (disclosed).**

- **No rekeying.** TS 33.210 wants it. A phone that asks gets NO_ADDITIONAL_SAS; an SA ends after 2^32 packets in a direction
  (about 4 TB with 1000 octets each), and extended sequence numbers are not offered.
- IPv4 only on the outside, inside IPsec and on N3. PDU sessions of type IPv6 pass, being the payload.
- No IKE fragmentation, no MOBIKE: a phone that changes its address, or whose NAT changes the port, has to register again.
- One AMF at a time: `amf_hosts` is a list for failover. Lost N2 releases all phones. No AMF choice by GUAMI or slice.
- NG Reset, AMF Configuration Update, UE Context Modification and Overload Start are answered with an Error Indication.
- A child SA that the phone deletes ends the traffic of the session, and the AMF is not told.
- All N2 messages use SCTP stream 0.
- A flow with a guaranteed rate gets no SA of its own, and no DSCP is set.
- Trusted access: no fast move between access points (K_FT, TS 24.502 7.3A.7). At registration the location has the
  address 0.0.0.0, as the phone has none yet. The interface to the access point is not specified by 3GPP; this is RADIUS
  as Wi-Fi has it.
- State is in memory: a restart ends all connections.
- CONGESTION is sent without a back-off timer.
- Speed was not measured. The user plane copies each packet through the program.
- The Compose services and Helm charts were not started; the test runs the programs in containers of its own.
- Metrics for Prometheus, but no OpenTelemetry spans.
- A commercial phone was not tried.

**Verified.** `scripts/test/n3iwf-in-containers.sh` with our `n3iwf`, free5GC's phone (`b0c644c7`, unchanged) and the real NFs:
the phone registers, gets a session and has UDP traffic up, then down, in three rounds: 15010 of 15010 packets arrive. A capture
between phone and N3IWF has ESP only. After 3 s without access the traffic goes on; after a longer break the N3IWF gives the
phone up, and it registers again. The charging records equal the UPF's count: 15482144 octets. As this phone offers no
algorithms of TS 33.210, the test runs with AES-CBC and SHA-1, and with both settings for the Linux kernel on.

`tests/fuzz/fuzz_ike.cpp` feeds the parsers of IKE, EAP-5G and RADIUS with random data, each night in CI.

`tests/conformance/test_non3gpp_gateway.cpp` (24 tests) has a phone, an access point and an AMF in the test: registration, both
sides' keys, sessions, refusals, loss, NAT, cookies, changed messages, trusted access with K_TNAP and K_TIPSec. It ran with the
address and undefined-behaviour sanitizers too. 

`scripts/test/tngf-in-containers.sh`, 2026-12-25, with our `tngf`, two access points (`hostapd`) on the kernel's simulated
Wi-Fi, free5GC's phone (`4e8ad072`) and the real NFs: the phone signs on to the Wi-Fi with its 5G subscription, registers,
gets a session, and has UDP traffic up, then down. Its access point goes away, and it comes back at the other one. 5005 of
5005 packets arrive, and the charging records equal the UPF's count: 5188185 octets. The phone starts anew at the second access
point; its session does not go on. It offers only NULL, SHA-1 and group 14, and both settings for the Linux kernel are on.

**Two faults of that phone are corrected in our build of it** (`build-tngf-peers.sh`), because our side is right to refuse
them: its offer for IKE names the protocol ESP (RFC 7296 3.3.1), and it never raises its NAS COUNT, so that each message
after the first is a replay (TS 33.501 6.4.3). A setting in the gateway for the first was tried and taken out again: a peer's
fault is no reason for a looser product.

The first runs with free5GC's phone found two defects, both when it starts again with the SPIs it had before: the new
attempt was ignored, and then the kernel refused its SA while the old one was ending. Each has a test now.
