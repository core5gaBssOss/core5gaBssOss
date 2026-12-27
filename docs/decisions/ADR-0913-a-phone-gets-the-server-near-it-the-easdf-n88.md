## ADR-0913: A phone gets the server near it: the EASDF (N88)

**Date:** 2026-12-26. **Status:** Accepted. Reference point N88, step 8 of the N1 to N100 program.

**Context.** An application can have servers in many places. The one near the phone answers faster, and its traffic need not cross the
network. The name server of the application picks the server, and it must know where the phone is. An address of our pool does not tell it.
We could lead a flow out at a near UPF (ADR-0883) only when an application function or the PCF asked for it.

**The procedures**, TS 23.548 clause 6.2.3.2.2 (session breakout, dynamic), TS 23.502 clause 4.3.5.4, TS 29.556 clauses 5.2, 5.3 and 6.1
(`TS29556_Neasdf_DNSContext.yaml`, `TS29556_Neasdf_BaselineDNSPattern.yaml`), RFC 1035, RFC 7871 (client subnet).

**Decision.**

- New function `nfs/easdf`, a DNS resolver between the phones and the DNS servers of the operator. It has the contexts and rules of the SMF
  and the baseline patterns. It answers only addresses in `phone_networks`, so that it is no open resolver.
- The SMF gives a phone the address of the EASDF when the phone asks for a DNS server and a site is in reach of it. Before, our SMF gave no
  DNS server at all. A data network without sites gets the servers in `dns`.
- For a name of a site, the DNS server is told the client subnet of the site and never the address of the phone.
- The EASDF holds back an answer with a server of a site until the SMF has made the way there: an own QoS flow, an uplink classifier and an
  anchor at the site. So the first packet already takes the short way. Without an answer of the SMF in `smf_answer_time_ms` the phone gets
  its answer anyway, and the traffic takes the central way.
- The way is one PCC rule of the SMF with its own rating group. It uses the parts of ADR-0883 and of the charging per flow: no units, no
  traffic (the gate stays closed). Each site needs a rating group of its own; the SMF does not start
  with one used twice.
- The precedence of this rule is 90. The session's default rule has 100, and our UPF takes a flow's rule only when its value is lower.
- With `charging_enabled: false` the rule is not online. Else nobody would open its gate.

**Verified** on 2026-12-26.

- `EasdfDns.*`, `EasdfRules.*`, `Network.*` and `SmfEdgeDiscovery.*` (24 tests): DNS messages and damaged ones, rules and their order, held answers, limits, settings.
- `EasdfEndToEnd.*` (4), with a real NRF, EASDF and DNS servers.
- `scripts/test/edge-dns-in-containers.sh` with UERANSIM's gNB and phone, without charging: a name of the network leads to the central
  server. A name of the site leads to the near one; that answer took 14 to 17 ms with the new path in it, and 2 ms the next time. No
  packet to the near server was lost, and its answers reached the phone through the near UPF only.
- The same script with charging, the CHF and Doris: 13,210,038 octets over the site's UPF and 13,249,344 over the central one, and
  the session's final charging record has their sum, 26,459,382.
- This run found three faults that the other tests had not: the precedence, the closed gate without charging, and a heartbeat of the EASDF
  without a token.
- CI's address sanitizer found a fourth: the server crashed when it ended while a TCP connection was open. Asio's `||` of two waits
  destroys, with GCC 15, a result that was never made when the waiting coroutine is destroyed. A time limit that closes the socket has
  taken its place; it also ends a connection at once after an error, where `||` went on until the time was over. With the address
  sanitizer `Network.ALongAnswerComesOverTcp` failed in 23 of 25 runs before, and in none of 25 after.

**Not done (disclosed).**

- The sites come from the settings of the SMF. Deployment information of an application function (NEF, UDR; TS 23.548 6.2.3.4) is not used.
- IPv4 only: DNS servers for phones, sites and client subnets.
- No DNS over TLS or HTTPS between the phone and the EASDF. A phone that uses its own DNS server passes the EASDF by.
- The site is chosen when the session starts. A phone that moves keeps it, and is not told to ask again (TS 23.548 6.2.3.3).
- The flow to a site stays until the session ends.
- One replica: contexts are in memory. After a restart names still resolve, but without the sites until the session is new.
- Two sessions with one address in different data networks: the newer context counts.
- The SMF does not use the baseline patterns. N6 routing information of a site is not used.
- N88a needs an I-SMF, which we do not have. Built since: [ADR-0924](ADR-0924-local-offloading-by-an-i-smf-n88a.md).
- Not run in Compose or in Helm.

**Rejected alternatives.** The SMF resolves names itself: the standard has the EASDF for it, and DNS traffic would load the SMF. The answer
to the phone at once and the way afterwards: the first packets would go to the near server over the central UPF, and be charged there. The
address of the phone as client subnet: outside our network it says nothing about the place, and it is personal data.
