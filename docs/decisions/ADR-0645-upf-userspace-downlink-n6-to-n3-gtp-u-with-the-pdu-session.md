## ADR-0645: UPF userspace downlink: N6 to N3 GTP-U with the PDU Session Container

**Date:** 2026-11-29. **Status:** Proposed.

**Context.** v0.3.0 item 1 (ADR-0572) is the downlink user plane. ADR-0642 (SMF) and ADR-0643
(AMF) made the gNB's downlink tunnel reach the UPF: after PDU Session Resource Setup the SMF sends
N4 Session Modification with a downlink Create PDR (PDI Source Interface Core, UE IP Address with
S/D = 1), a Create FAR (FORW, Destination Interface Access, Outer Header Creation GTP-U/UDP/IPv4
with the gNB's TEID and address) and, when the session has none, a Create QER with the QFI. The
UPF decoded the Outer Header Creation, logged it and accepted the request, but sent nothing: its
only datapath is the eBPF/XDP uplink decapsulation (ADR-0043). The user decided on 2026-11-27 that
the downlink starts in userspace, and approved this procedure list on 2026-11-29.

Specs, local copies (`specs/3gpp/MANIFEST.tsv`): TS 29.244 V19.6.0, TS 29.281 V19.2.0, TS 38.415
V19.1.0, TS 23.501 V19.8.0.

**Decision:**

- **Rule table.** `nfs/upf/src/downlink.{hpp,cpp}` keeps, per PFCP session (keyed by the session's
  uplink TEID, the key every other per-session datapath operation uses): the downlink target (UE
  IPv4 from the PDR's UE IP Address, TS 29.244 8.2.62, S/D = 1; gNB TEID and IPv4 from the FAR's
  Outer Header Creation, 8.2.56), the QFI (8.2.89) and the DL gate (Gate Status, 8.2.7). Session
  Establishment's and Session Modification's Create QER set the QFI; `register_qer`,
  `update_qer` and `remove_qer` set the DL gate for the downlink as they already did for the XDP
  program (no QER means an open gate); Session Deletion (`remove_teid`) forgets the session. A
  second downlink Create PDR / Create FAR for the same session (the path switch of ADR-0259)
  replaces the target.
- **N6 ingress.** `Datapath::enable_downlink` starts a thread that reads IP packets from the
  existing TUN device `upf-tun0` (until now only written to) with a bounded `poll()`.
- **PDR match (TS 29.244 5.2.1A).** The IPv4 destination address of the packet selects the
  session; no match, no downlink target yet, a non-IPv4 packet or a closed DL gate drops it.
- **Encapsulation.** A G-PDU (TS 29.281 V19.2.0 Figure 5.1-1, message type 255) with E = 1, S = 0,
  PN = 0 and one extension header, the PDU Session Container (type 0x85, Figure 5.2.1-3; Figure
  5.2.2.7-1 with length 1), holding DL PDU SESSION INFORMATION (TS 38.415 V19.1.0 Figure
  5.5.2.1-1): PDU Type 0, QMP = SNP = MSNP = 0, PPP = 0, RQI = 0, the QFI. TS 29.244 5.4.2 maps
  downlink traffic to the QoS flow through the QER's QFI; the gNB reads it from this container.
- **N3 send.** A UDP socket bound to the address the UPF already advertises in its F-TEIDs
  (`advertised_ipv4`, so no new configuration) sends each G-PDU to the gNB on UDP port 2152 (TS
  29.281 4.4.2.3). The source port is left to the kernel: the spec fixes only the destination port.
- **No datapath, no downlink.** Without CAP_NET_ADMIN/CAP_BPF there is no TUN device; the PFCP
  handling then accepts the downlink rules as before and logs that no packet is sent.

**Tests:** `tests/integration/test_upf_downlink.cpp` (`UpfDownlink.*`, 6 tests, in the
privilege-free `upf_datapath_internal_tests` target): byte-exact G-PDU against the three figures
above, IPv4 destination parsing, forwarding to the gNB tunnel with the session QFI, no send without
a rule or with the gate closed, target replacement and deletion. The 6 tests pass in a standalone
ASan/UBSan build of `downlink.cpp` plus the test file; `datapath.cpp` and `main.cpp` pass a
syntax-only compile. The `upf` binary and the CI targets were not built locally.

Update 2026-11-30: CI on this PR, merged with main after ADR-0643, failed
`AmfNgapTestGnb.PduSessionResourceSetupCarriesTheSmfTransferAndTheGnbTunnelReachesTheUpf`. The test
reads the gNB's tunnel from the UPF log (`peer TEID=..., peer IPv4=...`), and CI runs the UPF without
a datapath, where this PR's warning had dropped those fields. The UPF now logs the received Outer
Header Creation (peer TEID and IPv4) for every well-formed downlink Create PDR, before the
UE-IP / datapath branches; the test is unchanged.

**Rejected alternatives.**

- *Kernel/XDP encapsulation now.* The user chose userspace first (2026-11-27); XDP encapsulation
  needs headroom adjustment and a redirect to a gNB-facing interface the lab does not have.
- *Bind the send socket to UDP 2152.* It would take the GTP-U port without reading uplink G-PDUs
  from it, and the XDP uplink is not on that interface either (below).
- *A new `n3_address` setting.* The F-TEID address is by definition the UPF's N3 endpoint for the
  gNB; a second setting could disagree with it.

**Disclosed.**

- **No end-to-end ping yet.** The XDP uplink decapsulation is attached to the lab veth `upf-n3`
  (ADR-0043), not to the interface a real gNB's G-PDUs reach, so a UERANSIM UE's uplink still does
  not arrive at the TUN device; a ping needs both directions. This PR delivers the downlink half
  only. Receiving uplink G-PDUs on the advertised address is a separate, follow-up decision.
- **Routing toward the TUN device is not set up by the UPF.** A packet reaches `upf-tun0` only if
  the host routes the UE address pool there (for example `ip route add <pool> dev upf-tun0`);
  the UPF does not add that route.
- One downlink PDR per session, IPv4 only, exact destination match: no SDF filters, no precedence
  among several PDRs, no IPv6 (v0.3.0 item 2).
- The DL Maximum Bitrate of the QER is not enforced.
- **No URR counts downlink octets.** Usage reports to the SMF and CHF still count uplink only.
  Whether the downlink should be counted is an open question for the user (charging behaviour).
- No buffering (no BAR): a packet for a session without a downlink target is dropped.
- No measurement counters for the downlink (TS 28.552 measurements are v0.3.0 item 5) and no
  throughput number: none was measured.
- The LI CC-POI is not called for downlink packets (v0.3.0 item 4).
