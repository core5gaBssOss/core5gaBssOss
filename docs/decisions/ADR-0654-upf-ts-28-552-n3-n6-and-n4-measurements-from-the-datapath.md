## ADR-0654: UPF TS 28.552 N3, N6 and N4 measurements from the datapath

**Date:** 2026-12-02. **Status:** Proposed.

**Context.** ADR-0572 v0.3.0 item 5 asks for UPF and SMF TS 28.552 measurements from the datapath,
and a first UPF throughput number that is measured, not claimed. The SMF already exports the TS
28.552 5.3.1.3-5.3.1.5 PDU session counters (ADR-0262). The UPF exported only SBI call counts.

TS 28.552 was not in `specs/`. V19.9.0 (`28552-j90.zip`) was taken from the 3GPP archive
(www.3gpp.org/ftp/Specs/archive/28_series/28.552/) and its clause 5.4 read. Every measurement
name below is quoted from it.

The user approved this track on 2026-12-02. The approved scope:
- TS 28.552 counters from the UPF datapath: GTP-U packets and octets in and out on N3, and N6
  traffic.
- SMF session counts.
- Export as OTel metrics.
- Then a first UPF throughput number.

**Decision:**

- **Counters.** `nfs/upf/src/measurements.hpp` holds header-only atomic counters, and the
  datapath threads count into them:

  | TS 28.552 V19.9.0 | Name | Counted |
  |---|---|---|
  | 5.4.1.1 | GTP.InDataPktN3UPF | per G-PDU the GTP-U entity accepted on N3 |
  | 5.4.1.3 | GTP.InDataOctN3UPF | its octets |
  | 5.4.1.2 | GTP.OutDataPktN3UPF | per G-PDU sent to the gNB |
  | 5.4.1.4 | GTP.OutDataOctN3UPF | its octets |
  | 5.4.2.1 | IP.N6IncLinkUsage | IP octets read from the N6-facing TUN device |
  | 5.4.2.2 | IP.N6OutLinkUsage | IP octets written to it |
  | 5.4.3.1.1 | SM.N4SessionEstabReq | on receipt of a PFCP Session Establishment Request |

- **Incoming N3.** 5.4.1.1 a) counts GTP data PDUs "accepted and processed by the GTP-U protocol
  entity".
  - A G-PDU that parsed counts, whatever the forwarding decision: forwarded, unknown TEID, closed
    gate, or empty.
  - A datagram that is not GTP-U, is malformed or carries an unsupported comprehension-required
    extension header does not count. Nor does a signalling message (Echo, Error Indication, End
    Marker).
  - Both uplinks count: the userspace N3 socket (ADR-0647) and the XDP lab path. On the XDP path
    the ring buffer only carries accepted G-PDUs, each 8 header octets plus the T-PDU.
- **Octets.** TS 28.552 does not say which layers the octets of a GTP data packet include. Here
  they are the GTP-U message: the header with its optional fields and extension headers, plus the
  T-PDU. UDP and IP headers are not included, and neither are octets after the GTP-U Length.
- **N6 link usage.** It is defined over IETF RFC 5136 link usage. It is exported as cumulative
  octet counters, and a link usage over a granularity period is their rate, which the metrics
  backend computes. The N6RP is the TUN device, `upf-tun0`.
- **Export.** The datapath counters are OTel observable counters, read from the atomics on each
  collection (`observe_measurement` in `main.cpp`):
  - `upf_gtp_in_data_pkt_n3_total`, `upf_gtp_out_data_pkt_n3_total`;
  - `upf_gtp_in_data_oct_n3_total`, `upf_gtp_out_data_oct_n3_total`;
  - `upf_ip_n6_inc_octets_total`, `upf_ip_n6_out_octets_total`.

  `upf_sm_n4_session_estab_req_total` is an ordinary counter on the PFCP thread. Each description
  names the clause and the TS 28.552 measurement. Without a datapath nothing is forwarded, so the
  datapath counters are not exported rather than exported as zeros.

**Verification.**

- `tests/integration/test_upf_measurements.cpp` has three `UpfMeasurements.*` tests, in the
  `upf_datapath_internal_tests` target. They run the real `uplink::SessionTable::route` outcomes
  and check three things:
  - which datagrams count as N3 data PDUs;
  - that the octet count stops at the GTP-U Length;
  - the per-direction accumulation.

  All three passed locally: test file plus `uplink.cpp`, built with `-Wall -Wextra -Wconversion`,
  no warnings.
- `nfs/upf/src/main.cpp` and `nfs/upf/src/datapath.cpp` were syntax-checked against the build's
  compile database. Counting packets in the running datapath needs CAP_NET_ADMIN/CAP_BPF and a
  traffic source. That has not been run.

**Disclosed, not implemented.**

- **No throughput number.** The UPF throughput number that item 5 asks for has not been measured.
  It needs the lab with a gNB/UE (UERANSIM) or a GTP-U traffic generator against the running UPF.
  That is the next step, and no figure is claimed here.
- **SM.N4SessionEstabFail** (5.4.3.1.2) counts responses carrying a rejection cause. This UPF never
  sends one: a request it cannot decode gets no response, which is itself a gap. So the counter is
  not exported.
- **Subcounters** are not split per S-NSSAI or per 5G VN internal group ID (optional in 5.4.1.1
  to 5.4.1.4).
- **Other clauses** are not counted:
  - 5.4.1.5-5.4.1.10: volume per 5QI, packet loss, round-trip delay, out-of-order;
  - 5.4.3.2: N4 session reports;
  - 5.4.4: N9;
  - 5.4.5: UPF packet delay;
  - the rest of clause 5.4.
- **Downlink cost.** The SMF already had its 5.3.1.3-5.3.1.5 counters, and nothing changes there.
  The downlink counts on the userspace path only, which is the only downlink.
- **No file reporting.** Measurements are exported as OTel/Prometheus metrics, not as TS 28.550
  performance data files or a TS 28.532 streaming interface.

**Rejected alternatives.**

- *Count in the XDP program with BPF map counters.* Only the lab veth path goes through XDP. The
  userspace N3 socket (ADR-0647) and the downlink never do, so userspace counters cover both
  directions in one place.
- *Synchronous OTel counters on the packet threads.* That makes a meter call per packet. Relaxed
  atomics read at collection time cost one increment per packet.
- *Counting the UDP payload or the IP datagram as the GTP octets.* Both are defensible readings of
  "octets of GTP data packets"; the GTP-U message is the protocol entity's own PDU. The choice is
  disclosed above.
