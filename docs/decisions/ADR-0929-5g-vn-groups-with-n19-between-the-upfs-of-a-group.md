## ADR-0929: 5G VN groups, with N19 between the UPFs of a group

**Date:** 2026-12-27. **Status:** Accepted. Reference point N19, step 8 of the N1 to N100 program.
Builds on ADR-0878 (uplink classifier and N9) and ADR-0873 (state over a restart).

**Context.** N19 is between two PDU session anchor UPFs, for 5G LAN-type services (TS 23.501 V19 5.29): the phones and machines of one 5G
VN group reach each other as in a private network. Until now each packet of a phone left at N6, and nothing kept a group to itself.

**The specification.** TS 23.501 5.8.2.13.0 and 5.8.2.13.1 (the two-step forwarding through "5G VN internal", and the N4 rules), 5.29.3 and
5.29.4 (local switching, N19-based and N6-based forwarding); TS 29.244 V19.6.0 5.23, 8.2.2, 8.2.4, 8.2.24, and the feature GCOM of 8.2.25;
TS 29.281 V19.2.0 for GTP-U on N19.

**Decision.**

- **A group is a data network and a slice of its own** (5.29.3), named by a Network Instance on N4. The setting `vn_groups` of the SMF has
  them. Who may join is what it is for every data network: the session subscription at the UDM.
- **A member's packet is classified twice.** Its own session sends it to "5G VN internal" instead of N6. There it goes to the member at this
  UPF, into the N19 tunnel to the UPF that has the member, or to what the match-all rule says: N6 with `n6`, else it is discarded. A group
  without `n6` has no way in from N6 either.
- **The SMF keeps a group-level N4 session at each UPF that has a member**: one N19 tunnel endpoint for all the other UPFs, one FAR per
  other UPF and one PDR per member there. A thread compares what each UPF has with what it should have and sends the difference, so
  a member that comes, goes or moves, and a UPF that is lost, are all the same case. A UPF that refuses a change gets a new session.
- **After a restart of the SMF** the new group-level sessions come first, and then the old ones go. Only their SEIDs are stored.
- **A packet from N19 never goes into another N19 tunnel**: every UPF of a group has a tunnel to every other, so that would be a loop.
- **Charging does not change.** The sender's session counts what it sends, the receiver's what it gets, each with its own quota, QoS and
  buffering for an idle phone. A packet that the group's rules discard is on nobody's bill.
- **A UPF takes part only if it says so** (GCOM). The setting `vn_max_remote_members` of the UPF limits the rules; 0 switches it off.
  The SMF gives a member no other UPF, and refuses the session when there is none.

**Rejected.** One N19 tunnel per pair of UPFs: the receiving UPF does nothing different with the sender's identity. Address ranges per UPF
instead of a rule per member (the example in 5.8.2.13.1): the SMF gives addresses from one pool for all UPFs, so a range says nothing.

**Verified** on 2026-12-27.

- `VnGroups.*`, `VnTable.*`: the SMF's rules, read and applied by the UPF's own code: both ways between members, isolation between groups,
  moves, a hundred members, a lost UPF, a restart, a refusal, the limit.
- `UpfIdleDatapath.MembersOfA5gVnGroupReachEachOtherHereAndOverN19AndNobodyElse`: the real UPF with real packets, and the usage of each.
- `scripts/test/vn-group-in-containers.sh`: two UERANSIM phones at two UPFs, an idle one, and the loss of a UPF.

**Not done (disclosed).**

- **IPv4 unicast only.** No Ethernet sessions, no broadcast or multicast inside a group; an IPv6 packet of a member goes only to N6.
- **Groups are settings of the SMF.** The groups that an AF creates through the NEF (`5GLANParameterProvision`) are stored by the UDM and
  UDR, but the SMF doesn't read them.
- **One SMF serves a group.** Several SMF sets, and members at a partner network, aren't supported (5.8.2.13.0).
- A device on N6 is reached and reaches the members, but its packets don't pass the group's internal interface.
- A member's session gets no uplink classifier in this network: rules of the PCF for a local way out are not used for it.
- The first packets to a member that has just come to another UPF can be lost until the rules are there.
- The tunnels have no protection of their own; the operator's transport has to give it, as for N3 and N9 (TS 33.501 9.9, IPsec).
