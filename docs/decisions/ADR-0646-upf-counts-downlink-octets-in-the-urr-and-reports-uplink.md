## ADR-0646: UPF counts downlink octets in the URR and reports uplink, downlink and total volume

**Date:** 2026-11-29. **Status:** Proposed.

**Context.** ADR-0645 gave the UPF a userspace downlink but listed "no URR counts downlink octets"
as an open question: usage reports to the SMF (and so the charging the CHF does on them) counted the
uplink only. The user decided on 2026-11-29 that the downlink is counted for charging. TS 29.244
V19.6.0 5.2.2.2 also says: "For the volume-based measurement method, the UP function shall include
all the counters (Total, Uplink and Downlink) of the URR in the Volume Measurement IE in the Usage
Report IE". The UPF sent the Total Volume only, so its reports were not conformant even before
the downlink existed.

The uplink count lives in the kernel: the XDP program adds each decapsulated T-PDU's length to the
session's `urr_map` entry and raises a ring-buffer event when the count crosses the Volume Threshold
or Volume Quota, with one-shot latches (ADR-0050).

**Decision:**

- **The downlink is counted in userspace.** `nfs/upf/src/usage_meter.{hpp,cpp}` (`upf::usage::Meter`)
  keeps each session's downlink count and its own copy of the threshold, the quota and the two
  latches. The downlink thread adds the length of each T-PDU it has sent to the gNB, which is the
  IP packet without the GTP-U encapsulation, the same quantity the XDP program counts for the
  uplink. A packet the gate drops, one with no rule, or one whose `sendto` fails is not counted.
  A session without a URR is not measured, as for the uplink.
- **Crossings are decided on Total = Uplink + Downlink, once.** Every threshold or quota crossing
  the UPF reports goes through `Meter::check`, which reads the uplink count from `urr_map`, adds the
  downlink and applies the latches, in the kernel's order (quota first, else threshold). It runs
  in three places:
  - after each counted downlink T-PDU (downlink thread);
  - after each uplink T-PDU once the session has downlink octets (ring-buffer thread), because the
    sum can cross where the uplink alone has not;
  - on the kernel's own event, which then only means "the uplink alone crossed". The meter drops
    it if a userspace check already reported that crossing.
  Create URR provisions the meter and Update URR re-arms it with the counts carried on (5.2.2.2
  NOTE 1), mirroring `register_urr` and `update_urr_thresholds`.
- **Usage reports carry all three counters.** Session Report Request (7.5.8.3) and Session
  Deletion Response (7.5.7.2) now encode the Volume Measurement with TOVOL, ULVOL and DLVOL
  (`pfcp_core::encode_volume_measurement`, #99). The SMF reads the Total Volume, which
  now includes the downlink; #99 made `decode_volume_total` accept the 25-octet form.
- `Datapath::UsageReportHandler` and `Datapath::remove_teid` now pass `upf::usage::Volumes`
  (total, uplink, downlink) instead of one total. The handler can now be called from two threads.
  `TeidSessionStore` and `ReportSender` were already mutex-protected, and the PFCP sequence
  number is atomic.

**Tests:** `tests/integration/test_upf_usage_meter.cpp` (`UpfUsageMeter.*`, 6 tests, in the
privilege-free `upf_datapath_internal_tests` target):
- downlink octets make the sum cross a threshold neither direction crosses alone;
- one report per crossing until Update URR re-arms it, with the counts carried on;
- quota before threshold;
- no URR means not measured;
- 0 means not provisioned;
- deletion returns and forgets the count.

`UpfDownlink.PacketForTheUeIpGoesToTheGnbTunnelWithTheSessionQfi` now also checks the session TEID
the downlink hands to the meter. The 12 `UpfUsageMeter`/`UpfDownlink` tests pass in a standalone
ASan/UBSan build. `datapath.cpp` and `main.cpp` pass a syntax-only compile. The `upf` binary was not
built locally, and no packet was counted on a live datapath: there is no end-to-end user plane yet
(ADR-0645).

**Rejected alternatives.**

- *Count the downlink in the eBPF program's `urr_map`.* Userspace cannot add to a hash-map value
  atomically while the XDP program adds to it: a read-modify-write would lose the kernel's
  concurrent increments. A second map that the XDP program reads would work, but changing the
  verified BPF program cannot be checked here (no privileges to load it), and the userspace meter
  needs none of it.
- *Let only the kernel decide crossings.* Downlink-only traffic, such as a UDP stream, would never
  be reported, and mixed traffic would be reported late.
- *Keep the Total-only Volume Measurement.* It does not conform to 5.2.2.2, and the SMF could not
  tell the directions apart.

**Disclosed.**

- The SMF and CHF still use the Total Volume only. The uplink/downlink split reaches the SMF in
  the Volume Measurement but is not decoded there or passed to the CHF (`uplinkVolume` /
  `downlinkVolume` in the charging data request): that is a follow-up.
- The charging outcome changes: a session's charged volume now includes its downlink.
- Reaching the Volume Quota still does not stop forwarding in either direction (ADR-0050, TS
  29.244 Annex C.2.1.1); the DL MBR is still not enforced, so the downlink is counted before any
  rate limit, which does not exist.
- Downlink usage is measured after the DL gate, as the uplink is after the UL gate. There is no
  measurement before QoS enforcement.
- No packet counts (MNOP not supported).
- A downlink T-PDU still in flight when the session is deleted is forwarded but not counted.
- Each check on the uplink path costs one `bpf_map_lookup_elem` system call per uplink packet, once a
  session has downlink octets. No throughput was measured.
