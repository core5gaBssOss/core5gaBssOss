## ADR-0893: The SMF works with another vendor's UPF, and the core and the UPF run on two machines

**Date:** 2026-12-25. **Status:** Accepted, for gaps NET-01 and NET-02 of ADR-0860. Run on two hosts on
2026-12-26 and 2026-12-27.
Changes the N4 rules of ADR-0092 and ADR-0642 and the N3 sockets of ADR-0645 and ADR-0647.

**Context.** Our SMF had only met our own UPF, on one host. With the UPF of Open5GS 2.7.7 as the peer (an independent
implementation, accepted by the user in ADR-0860) a session was not even accepted. Our own UPF did not
show the faults below, because it did not need what was missing.

**What was wrong at the SMF, by TS 29.244 V19.6.0.**

| Fault | Clause | Effect with Open5GS | Now |
|---|---|---|---|
| no PDN Type in the Session Establishment Request | Table 7.5.2.1-1, 8.2.79 | session refused | sent |
| a request of the UPF with the number of one of ours was taken as the answer | 6.4 | association or session failed by chance | told apart by the message type |
| Heartbeat Requests of the UPF were not answered | 6.2.2 | the UPF gives the SMF up | answered, with our Recovery Time Stamp |
| the answer to a usage report had the wrong SEID | 7.2.2.4.1 | the UPF cannot match it | the SEID of the UPF |
| no 3GPP Interface Type in the uplink rule | 8.2.118, optional in Tables 7.5.2.2-2 and 7.5.2.3-2 | uplink kept in a buffer, never sent to N6 | N3 3GPP access and N6 |
| **the downlink rule did not name the usage counter** | Table 7.5.2.2-1, URR ID | **downlink data was free** | named |

The last one matters most: the charging record had 15.1 of 30.2 million octets. Our UPF counts both directions of a session
in the session's counter, so bills with our own UPF were right.

**Decision.**

- The SMF sends what the table says. Requests of a UPF other than heartbeat and session report are logged and dropped.
- The interface types go only into sessions of 3GPP access that leave at the same UPF, where both ends are known to be N3 and N6.
  Local breakout and Wi-Fi keep the rules without them, which the standard allows.
- **`n3_bind_address` of the UPF**: the address of the host that the N3 sockets bind to. Empty, the default, is the
  advertised address, as before. In a container with published ports our UPF could not start its user plane, since the advertised
  address belongs to the host.
- `scripts/test/second-machine-upf.sh` starts a UPF (ours or Open5GS) and a data network on one machine,
  `scripts/test/two-machines.sh` the core, the gNB and the phone on the other. ICMP, TCP and UDP run both ways, then the phone's
  counters are compared with the charging records. They may differ only by the packets that iperf3 reports as lost.

**Run on 2026-12-25**, both halves on one host with an address each, about 30 million octets:

| UPF | ICMP both ways | Difference phone to charging records | TCP packets sent again |
|---|---|---|---|
| Open5GS 2.7.7 | 50 of 50 | -7368 octets | 6, uplink, five of 1400 octets and one of 368: the same number |
| ours | 50 of 50 | +32200 octets | 23 of 1400 octets, downlink: the same number |

**Run on two hosts**: the core, the gNB and the phone on one machine, the UPF and the data network on another, joined by Wi-Fi. Both pass.

| UPF | Date | ICMP both ways | TCP up / down | UDP lost up / down | Phone | Charging records | Difference, and what the lost packets explain |
|---|---|---|---|---|---|---|---|
| Open5GS 2.7.7 | 2026-12-26 | 50 of 50 | 11272192 / 10485760 | 5 of 3126 / 0 of 3130 | 30901153 | 30972013 | 70860; -33140 to 109500 |
| ours | 2026-12-27 | 50 of 50 | 11272192 / 10485760 | 0 of 3126 / 93 of 3199 | 30882533 | 31063933 | 181400; -13500 to 198204 |

The records count at the UPF, so a packet lost on the Wi-Fi after it is in them and not at the phone. In the second run our UPF was
built from `f9bf4d86` and the core from `37f26680`. No speed is given: it would be that of the Wi-Fi.
Its final usage report, in the log on the other machine, has the same 31063933 octets as the charging records.

**Verified** on 2026-12-25: `SmfN4Identity` fails with the SMF before this change; 1010 conformance tests and the 219 integration
tests of the SMF, the UPF and the user plane that can run here pass; 17 phone tests and a paid call between two phones of
another vendor pass. The analytics test first failed because it judged its phone by the traffic of the tests before it; it
starts with a clean history now.

**Not done (disclosed).**

- The two hosts were joined by Wi-Fi. A run over a cable, with a measured speed, is still to come.
- No Network Instance is sent, so a UPF that picks its network by it needs a configuration without names, as here.
- IPv4 only. No local breakout, handover, quota that runs out or buffering for an idle phone was tried with Open5GS.
- An association that the UPF asks for (6.2.6) and a Node Report are dropped, not answered.
- A usage report for a session the SMF does not know is accepted with SEID 0; the standard has cause 65 for it.
- free5GC's UPF was not tried.

**Rejected alternatives.** Copying what Open5GS's SMF sends: its licence (AGPL) and guardrail 1 forbid it. Every change
follows the standard. Interface types in every rule: for Wi-Fi and N9 other values apply, and no peer to try them with.
