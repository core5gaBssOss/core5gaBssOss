## ADR-0872: The SMF chooses the UPF by data network, slice and area

**Date:** 2026-12-23. **Status:** Accepted. Closes gap SLI-02 of ADR-0860. Builds on ADR-0869 to ADR-0871.

**Context.** The SMF took the first UPF that the NRF named, and kept it for every session. It never noticed that a UPF was
gone. Without any UPF it still accepted sessions, which then carried nothing. The UPF registered one fixed slice and DNN.

**Decision.**

- UPF settings `served_slices` (slices with their DNNs), `served_tais` and `priority`. They go to the NRF as `upfInfo`
  and `priority` (TS 29.510). Without `served_slices` the UPF serves any session.
- The SMF keeps a pool of all UPFs that the NRF knows, with an N4 association to each. A new session gets a UPF that
  serves its slice, DNN and tracking area (TS 23.501 6.3.3.3): the lowest priority value first, then the lowest load the
  NRF reports, then in turn. A UPF that does not take the session is passed over for the next one.
- The AMF now sends the phone's location (`ueLocation`) when it creates the session.
- SMF setting `upf_heartbeat_seconds` (10): PFCP heartbeats (TS 29.244 6.2.2). A UPF is lost when it does not answer, or
  when its Recovery Time Stamp has changed: it started again and has no sessions.
- The sessions of a lost UPF are released with 5GSM cause #39 "reactivation requested" (TS 24.501 6.3.3), so the phone
  sets them up again on a UPF that is there. An idle phone is paged. One that does not answer in 40 seconds is given up.
- A UPF ends the sessions it still has from an SMF when that SMF associates again (TS 29.244 6.2.6.2.2). Before, a phone
  could get an address for which an old session was still in the UPF.
- A release now reaches the gNB (TS 23.502 4.3.4.2 steps 3 to 7): the SMF adds the N2 release request when the user plane
  is active, and the AMF sends the PDU SESSION RESOURCE RELEASE COMMAND (TS 38.413 8.2.2). Before, the gNB kept every
  released session, and refused the new one with the same ID. The first test run showed it.
- A phone that asks again for a session the AMF still has gets a new one; the old one is released first (TS 24.501
  5.4.5.2.5 item 12). Before, the AMF ignored the request, and the phone stayed without the session.
- A UPF is known by its N4 address. One that starts again registers with a new ID while its old profile is still at the
  NRF; taken for two, the second association ended the sessions the first had just got.
- A UPF that was killed left its N3 interface behind, and the next one ran without a user plane. It is removed now.
- SMF setting `require_upf` (true): a session that no UPF can carry is refused with 5GSM cause #26, before anything is
  opened at the PCF and CHF.
- Each session is charged with the ID of its own UPF (`uPFID`).
- With `usage_reporting_mode` `cumulative` the CHF settles on the Release alone. For a UPF that gives no final figure, the
  Release now carries the last one it reported. Otherwise the whole session would have been free.

**Not done (disclosed).**

- What a lost UPF counted since its last report is not charged. Nobody else knows it.
- A session whose set-up fails at the gNB is still kept by the SMF and AMF until the phone asks again.
- The phone gets a new IP address. Routing each UPF's address range on N6 is the operator's.
- The last reported figures are in the SMF's memory: an SMF that restarts loses them.
- Slice admission (NSACF) is asked again for the new session; the count of the released one follows the existing rules.
- No choice by DNAI, by analytics (NWDAF) or by UPF capability. A tracking area range given as a
  `pattern` matches nothing.
- The UPF does not report its load to the NRF, so load plays no part with this project's own UPF.
- A UPF does not notice a lost SMF: it keeps that SMF's sessions until the SMF associates again. It knows an SMF by the
  address and port it sends from, not by its Node ID. PFCP session retention is not there.
- A UPF that cannot start its user plane still accepts sessions, as before; it only logs an error.
- Moving a running session to another UPF (N9, SSC mode 3) is not there.

**Effect on an existing network.** An SMF without any UPF now refuses sessions; `require_upf: false` gives the old
behaviour. The integration tests that need no UPF use it.

**Verified (2026-12-23).**

- `scripts/test/upfs-in-containers.sh`: UERANSIM's phone and gNB, one SMF, two UPFs in two containers, two data networks on
  two slices. Each session is on its own UPF and carries traffic. One UPF goes silent: the session is back on the other
  after 7.2 s, with heartbeats every 3 s. It answers again: it ends its old session. The other UPF is killed and started:
  both sessions are back after 3.6 s, with traffic.
- `SmfLostUpf`, `SmfNoUpf` (`test_smf_no_grant.cpp`): the last reported 18,000 octets are on the CHF Release; the exact
  release command and reject. `SmfUpfPool`: the choice. `AmfPduSessionResourceRelease`: bytes of an independent encoder
  (pycrate). `PduSessionEstablishment.ARepeatedRequestReplacesTheSession`.
- Not tried: a commercial phone or gNB; UPFs on two machines; the loss of a UPF with thousands of sessions; an idle phone
  when its UPF is lost; the default heartbeat of 10 s, where the loss is seen after 6 to 16 s.

**Rejected alternative.** Asking the NRF anew for every session: one more request per session, and the SMF still needs the
association and the heartbeats before it can use the answer.
