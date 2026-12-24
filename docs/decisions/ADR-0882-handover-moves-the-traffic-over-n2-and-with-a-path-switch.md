## ADR-0882: Handover moves the traffic, over N2 and with a path switch (MOB-01)

**Date:** 2026-12-24. **Status:** Accepted. Closes gap MOB-01 of ADR-0860. Amends ADR-0096 (N2 handover) and ADR-0747
(the simulator's fork).

**Context.** The messages of a handover were tested, its traffic was not. With traffic it did not work:

- After a path switch the SMF was never told, so the packets to the phone still went to the old gNB.
- The SMF moved them to the new gNB while the handover was only being prepared, and a cancelled one did not move them back.
- No End Marker was sent, so the new gNB could not know when the old path was empty.
- The AMF sent a wrong key count (NCC 0) with a key from the wrong message count. Only the flow of the session itself was
  offered to the new gNB. The old gNB was released at once. After a handover the new gNB's association did not know the phone.
  Two handovers to one gNB at the same time mixed up their answers.

**Decision.**

- N2 handover follows TS 23.502 4.9.1.3: prepare, execute, cancel. The UPF sends packets to the new gNB only when the phone
  is there (HANDOVER NOTIFY). A path switch (4.9.1.2, Xn) does the same with PATH SWITCH REQUEST.
- The UPF sends an End Marker on the old tunnel when it switches (TS 23.501 5.8.2.9, SNDEM in PFCP).
- What the old gNB still has is forwarded: directly when the gNBs say they can, else through the UPF, which gets a tunnel for
  it and gives it up `forwarding_release_milliseconds` after the handover. Forwarded packets are not charged a second time.
- Each session's QoS flows, also those the PCF added later, go to the new gNB.
- The AMF keeps the key chain (NH, NCC; TS 33.501 6.9.2) with the phone's security context, so it goes on after a restart.
- The AMF releases the old gNB `source_release_milliseconds` after the phone has arrived.
- Every SCTP association sends at once (SCTP_NODELAY). Without it a second small message waited up to 200 ms for an
  acknowledgement, which lengthened each handover, registration and CAP or MAP dialogue.

Settings, also on the operator screens: `handover.source_release_milliseconds` (AMF, N2), `handover.indirect_forwarding` and
`handover.forwarding_release_milliseconds` (SMF, N4).

**Rejected alternatives.**

- Switching the UPF when the new gNB accepts: that is what lost packets before the phone had moved, or for good on a cancel.
- The SMF builds the End Markers: TS 23.501 5.8.2.9 allows both; the UPF knows the last packet it sent, the SMF does not.
- A test with messages only: the old ones passed while every packet after a path switch was lost.

**Not done (disclosed).**

- One AMF and one SMF: no handover to another AMF (N14), no change of the UPF, no handover to 4G. The SMF is not told the
  target's identity (`targetId`).
- QoS flows that the new gNB does not take are not released towards the PCF. The phone's total limit (UE-AMBR) sent to the gNB
  is fixed.
- With N9 between two UPFs, the End Marker comes from the UPF at the gNB, packets on their way over N9 may follow it.
- A cancel waits in the phone's queue while the new gNB has not answered, up to 10 s.
- A security context stored before this change has no key chain; the first handover then assumes the usual message count.
- The simulator: no measurements, no random access, no re-establishment; its link between gNBs is not XnAP. The simulated radio
  takes no time, so the figures below are those of the core and the gNBs, not of a real phone. The phone does not register
  again in another tracking area.
- Not tried with a commercial gNB or phone, with voice, or with many phones at once.

**Verified.** `scripts/test/handover-in-containers.sh`: UERANSIM's phone and two gNBs, 1000 packets a second of 1200 octets each
way while the phone moves.

| Case, four runs each | Lost up | Lost down |
|---|---|---|
| no handover (control), handover cancelled | 0 | 0 |
| N2, forwarding through the UPF | 0 | 0 |
| N2, forwarding between the gNBs | 0 | 0 |
| Path switch (Xn), forwarding | 0 | 0 |
| N2, no forwarding | 0 | 2 to 12 |
| Path switch, no forwarding | 0 | 2 to 4 |

No packet came twice or out of order. The longest gap between two packets was 20 to 26 ms in every case, also without a
handover: it comes from the test's own command, so a handover's interruption is below what this test can see. Before
SCTP_NODELAY, N2 without forwarding lost 200 packets (200 ms). The UPF's report equals what was sent (51577008 octets each
way), and the last charging record equals the report (103154016). The new AMF tests fail with the AMF and SMF from before.
The other eleven phone tests pass too.

New tests: `ChangeOfGnb` (`tests/integration/test_amf_ngap_handover.cpp`), `SmfHandover` (`tests/integration/test_smf_handover.cpp`),
`UpfIdleDatapath.AHandoverEndsTheOldTunnelAndForwardsWhatItStillGot`, `SctpNoDelay` (203 to 208 ms without the change).
The 926 conformance tests pass. Of the 1335 integration tests, those that need Kafka or rights that this machine does not give
were skipped; the others pass.

**Correction to ADR-0881.** It says that its phone tests passed with the fork's branch. They ran with the same patch on
UERANSIM v3.4.0, except the traffic test; the branch was on v3.3.0, where a phone cannot come back from idle. The fork is now
on v3.4.0, and the phone tests ran with exactly the commit that `simulators/ransim/fetch-and-build.sh` fetches.
