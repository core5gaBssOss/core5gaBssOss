## ADR-0922: A session can go through two SMFs, at home and near the phone, N16 and N16a

**Date:** 2026-12-27. **Status:** Accepted. Reference points N16 and N16a, step 8 of the N1 to N100 program.
Builds on [ADR-0872](ADR-0872-the-smf-chooses-the-upf-by-data-network-slice-and-area.md) (UPF by slice and area),
[ADR-0878](ADR-0878-n9-and-local-breakout-an-uplink-classifier-at-a-upf-near.md)
(two UPFs in a row) and
[ADR-0919](ADR-0919-visitors-are-charged-by-their-home-network-n47.md) (sessions of visitors).

**Context.** Until now one SMF had the whole session. Two cases need two: a visitor whose data leaves in the home network (home-routed
roaming, N16), and a phone outside the area of the SMFs of its data network (N16a, for example a company network with one SMF in another
city).

**The procedures.** TS 23.502 V19.9.0 4.3.2.2.2 and 4.23.5.1 (establishment), 4.2.3 and 4.2.6 (idle and back), 4.3.3.3 (change by the
network), 4.3.4.3 (release); TS 23.501 V19.8.0 5.34.3 (selection of an I-SMF); TS 29.502 V19.8.0 5.2.2.7 to 5.2.2.10 and
`TS29502_Nsmf_PDUSession.yaml`; TS 29.244 V19.6.0 8.2.64 (Outer Header Removal); TS 24.501 for what the UE gets.

**Decision.**

- One program plays both roles. The *anchor* (H-SMF or SMF) has the address, the policy, the charging and the UPF to the data network. The
  *serving* SMF (V-SMF or I-SMF) talks to the AMF and has a UPF near the phone that only passes packets on. It asks no PCF and no CHF.
- The anchor builds the UE's accept as always, then takes it apart into the members of `PduSessionCreatedData`. The serving SMF puts it
  together again, so the UE gets the same octets as from one SMF. A test compares them.
- A change of the QoS goes to the serving SMF first. The anchor's UPF and the charging change when the gNB has taken it.
- The serving SMF's callback URI has a random key. TS 29.500 Annex B sends callbacks without a token, so the key is what a stranger lacks.
- Requests between two networks go through the SEPPs. Only networks of `partner_networks` are served, and the subscriber has to belong to
  the network that asks or answers. `chf_api_root` is optional there now: without it the partner has home-routed sessions only.
- The AMF asks the NRF for an SMF of the DNN in the phone's area. If there is none, it takes an SMF that serves the area and gives it the
  addresses of the SMFs of the DNN (`smfUri`, `additionalSmfUri`).
- The anchor doesn't look at the phone's area when it chooses its UPF. The first phone test failed because it did.
- New settings of the SMF, also on its operator screen: `served_tais` (N16a) and `inter_plmn_api_root` (N16).

**Verified** on 2026-12-27.

- `N16.*`: the messages in both directions. `ISmf.*`: real NRF and two real SMFs, from the start to the end, with a call, an idle phone, a
  refusal and a session that replaces the one before.
- `NrfOtherNetworks.AHomeRoutedSessionLeavesInTheHomeNetwork`: two networks with real NRFs, SEPPs and SMFs.
- `AmfNgapTestGnb.EachSliceReachesItsSmfAndAnUnservedOneIsRefused`: a real AMF chooses the I-SMF.
- `PassedOnSession.*` and the datapath tests of the UPF: packets pass on, wait for an idle phone and keep their mark.
- `scripts/test/i-smf-in-containers.sh`: UERANSIM's phone behind an I-SMF and two UPFs. 20 of 20 packets in both directions, 5 of 5 for the
  idle phone, and both UPFs end the session.

**Not done (disclosed).**

- No I-SMF is put in, changed or taken out when the phone moves (TS 23.502 4.23.7 to 4.23.12, 4.2.3.2 with I-SMF). The change for an idle
  phone came with [ADR-0923](ADR-0923-the-i-smf-changes-when-an-idle-phone-comes-back-in-another.md).
- No charging and no lawful interception at the serving SMF. The V-SMF's own records (TS 32.255) are missing.
- Our AMF takes a home-routed session only when it is told so; it doesn't choose it from the subscription. Our AMF also registers no
  visitors yet.
- Flows that the gNB refuses at the set-up are not reported to the anchor. A change that the UE itself asks for is refused (#32).
- No `/retrieve`, no transfer of small data, no EPS interworking over N16, and no later path change or second way out for these sessions.
- The tunnel between the UPFs is IPv4 only. The sessions in it can have IPv6.
- When the anchor's answer is lost, the anchor keeps that session until the phone's next one with the same number replaces it.
- A change that an idle phone did not get is tried again every 30 s.
- N16 was tested with our own SMF at both ends and simulated UPFs, not with another vendor's SMF and not with a phone.

**Rejected alternative.** An own program for the V-SMF: it needs the same N4, N11 and N2 code, and NFs may not share private code.
