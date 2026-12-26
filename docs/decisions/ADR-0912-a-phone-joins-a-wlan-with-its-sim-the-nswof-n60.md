## ADR-0912: A phone joins a WLAN with its SIM: the NSWOF (N60)

**Date:** 2026-12-26. **Status:** Accepted. Reference point N60, step 8 of the N1 to N100 program.

**Context.** Operators let their customers use Wi-Fi in stations and shops without a password. The phone proves its SIM and its data then go
to the internet from there, not through the 5G core (5G NSWO). We had ways into the 5G core over Wi-Fi (N3IWF, TNGF) but not this one.

**The procedures**, TS 33.501 annex S.3.2, TS 29.273 clauses 4.1.2.5 and 4.2, TS 23.003 clauses 28.7.3, 28.7.9.2 and 28.7.12, TS 29.509
(`TS29509_Nausf_UEAuthentication.yaml`), TS 29.503 (`TS29503_Nudm_UEAU.yaml`), RFC 6733, RFC 4072, RFC 3539.

**Decision.**

- New function `nfs/nswof`. The WLAN speaks Diameter with it (SWa'), as TS 29.273 has it. It asks the AUSF over N60.
- SWa' has TLS with certificates of both sides, since the key of the phone crosses it. Only the peers in `wlan_peers` get in, and their name
  has to be in their certificate. `swa_tls` can switch TLS off for a network that has IPsec there.
- The identity has to be a SUCI for NSWO of a network in `home_plmns`. Decorated ones of roaming phones are understood.
- A login that waits for the AUSF does not hold up the others of the same WLAN.
- Trouble between our own functions, such as a token that the NRF does not give yet, is 5012 to the WLAN and never a refused phone.
- AUSF: with the NSWO indicator the WLAN gets the MSK, and there is no KAUSF, no KSEAF and no AKMA key. The indicator and the network name
  `5G:NSWO` only come together, so that a key for a WLAN is never one for a 5G network. The context ends with the login.
- The AUSF gave the MSK to AMFs too. TS 29.509 has it for an NSWOF only, so it does not any more.
- UDM: always EAP-AKA' for NSWO, also for a subscriber of 5G-AKA, and only with `nswoAllowed` in the subscription; otherwise 403
  `AUTHENTICATION_REJECTED`. New customers get the value of `nswo_allowed` in the settings of `provisioning`; as shipped it is off.
- **A fault of our UDM, found with these tests.** It read the MSIN of an unconcealed SUCI as packed BCD, with the digits of each pair
  swapped.
  TS 29.503 has plain decimal digits (`suci-0-123-45-012-0-0-0123456789`). Our AMF sends the SUPI for such a phone and never met it; the AMF
  of another vendor would have got 404 `USER_NOT_FOUND` for it, or the vector of another subscriber.
- The WLAN gets back only the identity that the phone sent, never the IMSI from us. Whether that one is concealed is up to the phone.

**The specifications disagree on the network name.** TS 33.501 S.3.2 and TS 24.502 6.3a use `5G:NSWO`; the pattern of `ServingNetworkName` in
TS 29.503 does not allow it. The phone computes with this text, so another one cannot work. We send it, and do not check the pattern.

**Verified** on 2026-12-26.

- `NswoIdentity.*`, `NswoSwa.*`, `NswoLogins.*`, `NswoPeers.*` (10 tests): the examples of TS 23.003; messages and errors; what ends a login;
  unknown peers, a slow login, a silent peer.
- `Nswo.*` (3), with a real NRF, UDR, UDM, AUSF and NSWOF, the test being the WLAN and the phone: both have the same key, for a subscriber of
  5G-AKA and one of EAP-AKA', and no answer has the IMSI in it; a wrong answer, an unknown subscriber, one without NSWO, a stolen name of a
  WLAN; a SIM out of step.

**Not done (disclosed).**

- No real access point and no real phone were tried. Many access points speak RADIUS; they need an AAA proxy that makes Diameter of it.
- Diameter over TCP only, no SCTP. No Diameter routing: the WLAN or a proxy connects to the NSWOF itself.
- Not built: NSWO in standalone non-public networks and with a credentials holder (TS 33.501 I.10.5), priority access, load and overload
  control, the location of the WLAN.
- The NSWOF asks the AUSF in its settings and does not look for one at the NRF by routing indicator.
- One replica: the open logins are in memory.
- A login in which the phone never answers leaves its context in the AUSF, as other logins do.
- Not run in Compose or in Helm.

**Rejected alternatives.** RADIUS on SWa': TS 29.273 has Diameter. The login in the AUSF itself: it would face networks of others. TLS off as
shipped: the MSK opens the radio link of the phone.
