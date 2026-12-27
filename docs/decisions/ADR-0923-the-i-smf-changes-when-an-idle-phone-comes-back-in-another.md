## ADR-0923: The I-SMF changes when an idle phone comes back in another area, N38

**Date:** 2026-12-27. **Status:** Accepted. Reference point N38, step 8 of the N1 to N100 program.
Builds on [ADR-0922](ADR-0922-a-session-can-go-through-two-smfs-at-home-and-near-the.md) (sessions through two SMFs).

**Context.** With ADR-0922 the AMF gives a session an I-SMF in the phone's area. When the phone went to another area, the session stayed at
that I-SMF and its UPF, which may have no connection to the new gNB.

**The procedures.** TS 23.502 V19.9.0 4.23.4.3 (service request with a change of the I-SMF, steps 3 to 9 and 17) and 4.23.3 case e
(registration update); TS 29.502 V19.8.0 5.2.2.2.6 and 5.2.2.2.7 (create with `smContextRef`), 5.2.2.4 (`ismfReleaseOnly`), 5.2.2.6
(retrieve) and 5.2.2.8.2.10 (`PDU_SES_MOB`); `TS29502_Nsmf_PDUSession.yaml`.

**Decision.**

- The AMF remembers which sessions have an I-SMF. At a service request or a registration update of an idle phone it asks the NRF which SMF
  serves the new area. If it is another one, that SMF gets the address of the old SM context.
- The new I-SMF gets the `SmContext` from the old one, sets up its own UPF and tells the anchor (`PDU_SES_MOB`). The anchor moves the tunnel
  and from then on sends its requests to the new I-SMF. Address, policy and charging don't change.
- Then the AMF has the old I-SMF release its own part only.
- If any step fails, the session stays at the old I-SMF, and what the new one had set up is removed.
- An SMF gives an `SmContext` only for a session that it passes on, and only to SMFs of its own network.
- No new settings: `served_tais` and `served_slices` of each SMF and `smf_selection` of the AMF decide.

**Verified** on 2026-12-27.

- `ISmf.TheSessionGoesOnAtTheISmfOfTheNextArea`: real NRF and three real SMFs. The session goes to the next I-SMF, a call starts there, and
  it goes back with both QoS flows. The policy at the anchor stays the same one until the UE ends the session.
- `AmfNgapTestGnb.EachSliceReachesItsSmfAndAnUnservedOneIsRefused`: a real AMF moves the session with an I-SMF and no other one.
- `scripts/test/i-smf-in-containers.sh`: UERANSIM's idle phone comes back at a gNB in another tracking area. It keeps its address, 5 of 5
  waiting packets arrive, then 20 of 20 in both directions, through the UPF of the new area.
- That test found a fault: our UPF dropped packets for a passed-on session that had no gNB tunnel yet, and told the SMF nothing. Now they
  wait (`PassedOnSession.APacketWaitsForTheFirstTunnelToAGnb`).

**Not done (disclosed).**

- No I-SMF is put into a session that has none, and none is taken out when the phone comes to the area of the anchor. The I-SMF then stays.
- No change while the phone is connected (handover, TS 23.502 4.23.7 and 4.23.11), and none between two V-SMFs of different networks.
- Packets that wait at the old UPF for an idle phone are lost at the change: there is no forwarding tunnel (4.23.4.3 steps 6 to 8).
- The old I-SMF ends its part at once and not after a timer.
- The new I-SMF doesn't get the charging or tracing data of the old one, because our I-SMF has none.

- The simulated phone asks for no user plane when it is connected already, so in the phone test a packet from the network does that first.

**Rejected alternative.** The AMF ends the session and the phone makes a new one: its address changes and open connections break.
