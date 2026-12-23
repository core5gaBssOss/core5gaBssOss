## ADR-0863: The UPF buffers downlink packets for an idle phone and tells the SMF

**Date:** 2026-12-23. **Status:** Proposed.

**Context.** The SMF asks the UPF to buffer when a phone goes idle and pages it on a Downlink Data Report
(ADR-0660), and the AMF drives both (ADR-0755). The UPF accepted that Update FAR without doing anything: packets
for an idle phone went to the gNB that had released it, and the phone was never paged. Gap NET-03 of ADR-0860.

**Decision:**

1. The UPF applies Update FAR (TS 29.244 Table 7.5.4.3-1) to the session's downlink FAR: BUFF keeps packets, DROP
   discards them and what waits, FORW forwards again. For a FAR the session does not have, or with Update
   Forwarding Parameters, the answer is a rejection.
2. With NOCP the first packet is reported (Session Report Request with a Downlink Data Report and the PDR ID, 7.5.8.2).
   Another report follows only if packets still come after `report_again_seconds`: a report sent over UDP can be
   lost, and the AMF can refuse to page for the moment. The SMF ignores one while the AMF is paging.
3. When the phone is back (Create PDR / Create FAR with the new gNB tunnel, ADR-0642), the waiting packets go out in
   order, before newer ones. The Session-AMBR, the QoS flow and the usage counters apply when they are sent, so a
   discarded packet is not charged.
4. A packet stopped by a closed gate is neither kept nor reported.
5. Limits, in `config/upf.json` `dl_buffering` and on the operator screen of N4: 100 packets for each session, 64 MB
   in all, 30 s. A new packet that finds no room is discarded, and still reported.
6. Two counters: `upf_dl_buffered_packets_total` and `upf_dl_buffer_discarded_packets_total`.

Also fixed: the UPF answered modifications and deletions of a session without a URR with its own SEID instead of the
SMF's.

**Not done (disclosed).**

- The whole chain with a phone is not run yet: the packet that wakes it, the paging, the Service Request and the
  delivery through the real AMF, SMF and UPF together. NET-03 closes with that run.
- The UPF does not repeat a report the SMF has not answered (TS 29.244 6.4); point 2 covers a lost one only when more
  packets come.
- No BAR, so the SMF cannot set the limits; no buffering in the SMF; no paging policy by DSCP; no End Marker. IPv4 only.
- After the Session-AMBR's one-second burst, released packets can be dropped by it like any others.

**Verified (2026-12-23).** `UpfIdleDatapath` (2 tests) with the real UPF process, its TUN device, eBPF program and
N3 socket, in a container (`scripts/test/upf-datapath-in-container.sh`), and the SMF's own message builders: one
report for three packets; all three and a fourth arrive once and in order at the second gNB; the final usage report
has exactly the octets sent; nothing arrives after DROP or past the age limit; the second report comes after the
interval. These tests skip in CI, which has no such container. `UpfDownlinkBuffer` (6) and `UpfN6Config` cover the
limits and run there.

**Rejected alternatives.** Buffering in the SMF (TS 23.501 5.8.3.3): user data over N4 for every idle phone. Buffering
in the kernel program: the downlink path is in userspace (ADR-0645).
