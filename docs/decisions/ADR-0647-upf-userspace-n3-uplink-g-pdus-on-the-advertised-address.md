## ADR-0647: UPF userspace N3 uplink: G-PDUs on the advertised address, UDP 2152, to N6

**Date:** 2026-11-29. **Status:** Proposed.

**Context.** ADR-0645 disclosed that a real gNB's uplink never reaches the UPF. The XDP
decapsulation (ADR-0043) is attached to the lab veth `upf-n3` (10.99.0.1/30), but the UPF tells the
gNB a different N3 endpoint: the F-TEID carries `advertised_ipv4`, which is the container's own
address in the lab (172.30.0.59, `"auto"`). Nothing listened on UDP 2152 there. The user approved
an uplink receive path on the advertised address on 2026-11-29. A gNB's G-PDUs also carry what the
XDP program never accepts: the optional fields and a PDU Session Container (E = 1). A gNB may send
Echo Requests, which TS 29.281 7.2.1 says a GTP-U peer "shall reply" to.

Specs, local copies (`specs/3gpp/MANIFEST.tsv`): TS 29.281 V19.2.0, TS 38.415 V19.1.0, TS 29.244
V19.6.0.

**Decision:**

- **N3 socket.** `Datapath::enable_uplink` binds a UDP socket to `advertised_ipv4`, port 2152 (TS
  29.281 4.4.2.3), and starts a thread that reads it with a bounded `poll()`, as the downlink
  does. The XDP program and the lab veth are unchanged. The two paths never see the same packet:
  the veth has another address.
- **Parsing (`nfs/upf/src/uplink.{hpp,cpp}`, pure).**
  - The header follows Figure 5.1-1: version 1 and PT 1, or the datagram is not GTP-U. Length
    must fit in the datagram; octets after it are ignored.
  - The Sequence Number, N-PDU Number and Next Extension Header Type octets are present when E, S
    or PN is set. Each is interpreted only when its own flag is set.
  - The extension header chain follows 5.2.1. A PDU Session Container (0x85) with UL PDU SESSION
    INFORMATION (TS 38.415 Figure 5.5.2.2-1, PDU Type 1) yields the QFI.
  - An unknown extension header is skipped when bit 8 of its type is 0 (comprehension not
    required, Figure 5.2.1-2). When bit 8 is 1 the message is discarded, because the PSA UPF is
    the endpoint receiver.
  - A zero-length or overrunning extension header is malformed.
- **Uplink PDR match (TS 29.244 5.2.1A).** The TEID selects the session: every TEID
  `register_teid` registers, which is the session's Local F-TEID. `register_qer`, `update_qer`
  and `remove_qer` mirror the QER's UL gate (8.2.7), as they mirror the DL gate for the downlink.
  Session Deletion forgets the session. An unknown TEID, a closed gate, another message type
  (Error Indication, End Marker) or an empty G-PDU drops the datagram.
- **To N6.** The T-PDU is written to the TUN device `upf-tun0`, as the XDP path's ring-buffer
  records are.
- **LI.** The CC-POI gets the G-PDU as received, header and extension headers included (X3
  payload "GTP-U message", ADR-0484).
- **Usage.** A T-PDU written to N6 is counted in the session's URR. The meter (ADR-0646) now keeps
  a userspace uplink count beside its downlink count, and Uplink = the kernel's `urr_map` count +
  the userspace count. Threshold and quota crossings are decided on the total as before.
- **Echo.** An Echo Request (S = 1, 5.1) is answered with an Echo Response:
  - S = 1, the request's Sequence Number copied (4.3), TEID 0;
  - the mandatory Recovery IE (type 14, TV, Table 8.1-1) with restart counter 0 (8.2);
  - sent from port 2152 to the request's source address and port (4.4.2.2).

**Tests:** `tests/integration/test_upf_uplink.cpp` (`UpfUplink.*`, 8 tests, in the privilege-free
`upf_datapath_internal_tests` target):
- a gNB G-PDU with the PDU Session Container, byte-exact against the figures above;
- the minimal header, with trailing octets ignored;
- the UPF's own downlink encapsulation parsed back;
- an unknown extension header that is skipped, and one that requires comprehension;
- malformed headers (version, PT, length, extension length);
- the Echo Response byte for byte;
- TEID match, UL gate, End Marker, empty G-PDU and deletion;
- a gate set before the TEID is ignored.

`UpfUsageMeter.TheUserspaceUplinkAddsToTheKernelUplink` is new. All 21 `UpfUplink`, `UpfUsageMeter`
and `UpfDownlink` tests pass in a standalone ASan/UBSan build. `datapath.cpp` and `main.cpp` pass a
syntax-only compile. The `upf` binary was not built locally, and no G-PDU from a gNB was received:
not measured.

**Rejected alternatives.**

- *Attach the XDP program to the interface that owns the advertised address.* It would keep the
  uplink in the kernel. But the XDP program only accepts E = S = PN = 0, so it would need
  extension-header parsing in BPF, and the verifier cannot be exercised here (no privileges). The
  user chose userspace first for the downlink (2026-11-27), and the same reasoning applies.
- *One socket on port 2152 for both directions.* It would change ADR-0645's tested send path for
  no gain: TS 29.281 4.4.2.0 asks for a dynamic source port for G-PDUs anyway.
- *Ignore Echo Requests.* 7.2.1 makes the reply mandatory, and a gNB that sees no Echo Response
  may declare a path failure.

**Disclosed.**

- **No end-to-end ping yet, still.** With this PR both directions exist in the UPF, but the lab
  does not set up N6:
  - no route of the UE pool (10.45.0.0/16, `deploy/docker/lab/config/smf.json`) to `upf-tun0`;
  - no IP forwarding or NAT in the UPF container.
  That is a lab packaging change, outside the UPF (`deploy/`), and is the next PR. Even then, the
  ping is unmeasured until it is run.
- The UL MBR is not enforced on this path: the token bucket is in the XDP program.
- One uplink PDR per session, matched on the TEID only: no SDF filters, and no QFI match (the QFI
  is read but not used).
- No Error Indication for a G-PDU with an unknown TEID: 7.3.1 says the node "shall also return a
  GTP error indication to the originating node" when the TEID is not all zeros. No Supported
  Extension Headers Notification is sent when an unknown extension header requires comprehension
  (5.2.1, 7.2.3). Both cases are discarded without a reply, which is non-conformant.
- IPv4 N3 only. No Echo Requests are sent by the UPF (no path failure detection), and no
  Recovery Time Stamp IE (optional).
- One read thread, one `write()` per T-PDU and, once a session has userspace-counted octets, one
  map lookup per packet: no throughput was measured.
