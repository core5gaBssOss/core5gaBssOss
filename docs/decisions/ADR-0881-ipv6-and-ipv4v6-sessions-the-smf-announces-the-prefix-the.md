## ADR-0881: IPv6 and IPv4v6 sessions: the SMF announces the prefix, the UPF carries both

**Date:** 2026-12-24. **Status:** Accepted. Closes gap IPV-01 of ADR-0860. Amends ADR-0525 and ADR-0498.

**Context.** The SMF gave a phone an IPv6 prefix and nothing carried it. The UPF knew IPv4 packets only, no Router
Advertisement was sent, so a phone could not form an address (TS 23.501 5.8.2.2.3), and the gNB was always told "IPv4".

**Decision.**

- The SMF sends the Router Advertisements itself, through the UPF (N4-u: GTP-U between SMF and UPF, TS 29.244 5.3). Two more
  rules in the UPF take the phone's router and neighbour solicitations to the SMF, and the SMF's answers to the phone. What
  goes to or comes from the SMF is neither limited nor counted: it is on nobody's bill.
- The SMF sends the prefix when the session starts, on request, and again every `advertisement_interval_seconds` (6 h). Three
  advertisements at the start, 16 s apart, cover a lost one (RFC 4861 6.2.4). An idle phone is paged for it like for data.
- The UPF finds a session by its IPv4 address or by the /64 prefix. Limits, usage report, buffering, local breakout and
  filters of the PCF are the same code for both, so a session has one limit and one bill. Filters match behind IPv6 extension
  headers; a later fragment has no ports and matches only filters without ports.
- The UPF drops an uplink packet from an address that is not the phone's, IPv4 too. Before, it was forwarded.
- The gNB is told the real session type. IPv6 filters of a flow go to the phone (TS 24.501 9.11.4.13, component 21H).
- The PCF registers the prefix at the BSF and finds a session by an IPv6 address; the BSF answers for each address in the
  prefix. A binding that the BSF did not take is sent again every `bsf_retry_seconds`. Before, it was tried once, and calls
  of that phone had no QoS flow until its next session.
- Usage events of the UPF and session events of the SMF name the IPv6 prefix.

IPv6 is off until a pool is set: `ue_ipv6_prefix_pools` in the SMF, the same prefix in `n6.ue_pools` of the UPF. The `n4u`
settings of the SMF have the address, the MTU for the phone (1358, TS 23.501 5.6.10.4) and the interval. All are on the
operator screens. The SMF then needs UDP port 2152 on an address where no UPF has it, and stops at the start without it.

**Rejected alternatives.**

- The UPF sends the advertisements: TS 23.501 5.8.2.2.3 gives this to the SMF, and another vendor's UPF would not do it.
- DHCPv6 instead: it is optional for the phone, the Router Advertisement is not.
- One session per address family: two bills and two limits for one phone, and not what the gap asks for.

**Not done (disclosed).**

- No DNS server in the advertisement, no DHCPv6, no prefix delegation, no session with several prefixes. The phone is not told
  the MTU for IPv4.
- N3, N4 and N9 themselves run over IPv4. No voice over IPv6: the P-CSCF has IPv4 only.
- After a restart of the SMF with another N4-u address, solicitations of the running sessions are lost. The regular
  advertisements still arrive.
- The lab and the Helm charts have IPv6 off, and the UPF's container needs `net.ipv6.conf.all.forwarding=1` for it. The lab's
  NAT is for IPv4 only. Not tried there.

**Verified.** `scripts/test/dual-stack-in-containers.sh` with UERANSIM's phone and gNB. One session has 10.45.0.1 and
2001:db8:45::1, and the phone forms the second one from the SMF's advertisement. Ping, both directions: nothing lost. Offered
30 Mbit/s in each family, both together get 20.0 of the session's 20 Mbit/s, up and down. A flow of an IPv6 rule gets 6.0 of
its 6 Mbit/s. What arrives, the UPF's report and the charging record are the same number (38650064 octets in one run). A second
session has IPv6 only and works. UERANSIM knew IPv4 only: the change is in the project's fork, branch `ipv6-pdu-sessions`,
which `simulators/ransim/fetch-and-build.sh` now fetches. The nine other phone tests pass with it (corrected in ADR-0882: with
the same patch on UERANSIM v3.4.0).
New tests: `Ipv6Session`, `NeighborDiscovery` and `N4u` (`tests/integration/test_ipv6_session.cpp`), `PcfBsfBindings`,
`SbiIpAddress`, `BsfExistingBinding.ABindingIsFoundByAnyAddressInItsIpv6Prefix`.
The 926 conformance tests pass. Of the 1322 integration tests, those that need Kafka or a database that is not on this
machine were skipped; the others pass.
