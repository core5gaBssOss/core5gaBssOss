## ADR-0930: The AMF speaks N26: a phone goes between 5G and 4G in idle mode

**Date:** 2026-12-27. **Status:** Accepted. Reference point N26, step 8 of the N1 to N100 program, and its last one.
Builds on ADR-0903 (a phone that comes from another AMF) and ADR-0864 (NAS algorithms).

**Context.** N26 is between the AMF and the MME of a 4G core (TS 23.501 V19 4.3, 5.17.2). Without it a phone that changes to 4G has to sign
in
there from the beginning. This project has no 4G core of its own, so the MME is always somebody else's.

**The specification.** TS 23.502 V19 4.11.1.3.2 (5G to 4G in idle mode) and 4.11.1.3.3 (back); TS 33.501 V19.7.0 8.2, 8.6.1, 8.6.2, A.14.1
and
A.15.1 for the keys; TS 29.274 V19.6.0 7.3.5 to 7.3.7, 7.6 and 8.38 for the messages; TS 23.003 2.10.2 for the identities; TS 24.501
5.4.2.2, 5.5.1.3 and 8.2.25, and TS 24.301 8.2.29 for the phone's side.

**Decision.**

- **To 4G.** The MME sends the phone's TRACKING AREA UPDATE REQUEST. The AMF finds the phone by the GUTI that is mapped from its 5G-GUTI, and
  checks the request with the phone's 5G keys. Only then does it give the IMSI and a key derived for 4G. When the MME acknowledges it,
  the phone's PDU sessions are released, its slice places are given back, and its context goes. Its registration at the UDM is the MME's to
  end.
- **To 5G.** The phone's REGISTRATION REQUEST has a 5G-GUTI of an MME and that same request for 4G. The AMF asks this MME, maps the key, and
  starts the mapped security context with a SECURITY MODE COMMAND. The rest is the registration as before, without a new sign-in.
- **A phone that can go to 4G is told its algorithms there first.** It says that it can only in the protected part of its request, so this
  takes a second SECURITY MODE COMMAND. That happens only when `n26` is on. An MME asking for a phone that was never told is refused.
- **An MME must be able to serve a phone without a PDN connection**, since PDU sessions don't move. One that doesn't say so is refused.
- **Messages get lost on UDP**: requests are repeated, a repeated request gets the same answer once more, an answer is repeated until it is
  acknowledged, and a phone moves once.
- The setting `n26` of the AMF has the address, the MMEs by their identity, the timers and the algorithms in 4G. Off by default.

**Rejected.** Taking the Open5GS code for GTPv2-C: its licence (AGPL) doesn't fit, and N26 needs six messages of it. Asking every phone for
its 4G
capability in clear: TS 24.501 4.4.6 doesn't allow that. Registering without N26 as the only way (5.17.2.3): it is another
feature, and the reference point would stay open.

**Verified** on 2026-12-27.

- `Gtpv2c.*`, `N26Keys.*`, `N26Identity.*`, `N26Settings.*`, `N26Nas.*`: octets of the messages, keys against a derivation written in the
  test,
  identities, refused settings, and the NAS messages.
- `N26Alone.*`: an MME that is lost, repeats itself, refuses, or speaks another version.
- `N26.*`: the real AMF, NRF, AUSF, UDM, UDR and PCF with a scripted phone, gNB and MME: to 4G, from 4G, and from an MME that isn't known.
- `fuzz_gtpv2c`: 2.2 million inputs in 30 s without a finding, and from now on every night.

**Not done (disclosed).**

- **PDU sessions do not move** (EPS bearers, S5/S8): the SMF is no PGW-C. The phone sets up new ones; its IP address changes.
- **Idle mode only.** No handover of a connected phone (TS 23.502 4.11.1.2), so a call does not go on.
- **No real MME or 4G phone was tried**, and UERANSIM has no 4G. Many MMEs do not serve phones without a PDN connection, and those are
  refused.
- The UDM does not end a registration of itself when the phone is in 4G; that needs an HSS that tells it, which the tests don't have.
- Only this network's phones, IPv4, and one MME per identity. An ATTACH REQUEST is accepted in place of the update, but not tested.
- The Compose file and the Helm chart open no UDP port 2123: who switches N26 on has to publish it for the MMEs.
- **N26 has no protection of its own**: TS 33.501 wants IPsec under it, which the operator sets up.
