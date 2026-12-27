## ADR-0915: The NRFs of two networks work together: N27

**Date:** 2026-12-26. **Status:** Accepted. Reference point N27, step 8 of the N1 to N100 program. First part of roaming.

**Context.** A roamer needs functions of two networks. The AMF of the visited network must find the UDM or AUSF of the home network and
needs a token that this network accepts. The specification leads all of it through the NRF of each network. Our NRF knew only its own.

**The procedures**, TS 29.510 clauses 5.2.1, 5.2.2.5.3, 5.2.2.5.7, 5.2.2.7.3 and 5.3.2.2.3, TS 33.501 clause 13.4.1.2.2, TS 23.502 clause
4.17.5, TS 29.500 clause 5.2.3.2.15 (`TS29510_Nnrf_NFDiscovery.yaml`, `TS29510_Nnrf_AccessToken.yaml`, `TS29510_Nnrf_NFManagement.yaml`).

**Decision.**

- When an NF names another network (`target-plmn-list`, `targetPlmn`, `plmnId` of a subscription), our NRF asks the NRF there and passes
  on the answer. The networks and their NRFs are in `partner_networks`. The addresses that a request brings (`hnrf-uri`,
  `hnrfAccessTokenUri`, `hnrfUri`) are not used: an NF could else lead the NRF to any server.
- The requests go through the SEPP of the network (`sepp_base_url`), with `3gpp-Sbi-Target-apiRoot`.
- Before a token request leaves, our NRF checks who asks, as for a token of its own. The other NRF relies on that.
- A token for another network's NF names both networks (`consumerPlmnId`, `producerPlmnId`).
- Another network may discover, subscribe and get tokens. It may not list, read or change registrations: 403.
- It sees only NFs and services with an `interPlmnFqdn`, by that name, and no IP address.
- The network that a request comes from is what our SEPP says in `3gpp-Sbi-Originating-Network-Id`. The SEPP refuses a request that names
  another network than the one at the other end of N32 (`ORIGINATING_NETWORK_ID_MISMATCH`), and adds the header when it is missing. The
  NRF takes it only from a connection with a certificate of the SEPP.
- A subscription there gets the ID `<MCC><MNC>-<ID there>`, so that our NRF keeps nothing about it. Its notifications come to the NF
  through both SEPPs.

**Verified** on 2026-12-26.

- `NrfOtherNetworks.*` (4), with two real NRFs and two real SEPPs: discovery, token, subscription with a notification, and the refusals:
  no agreement, a wrong certificate, a service not offered, a change from outside, a network that poses as a third one.
- `NrfOtherNetworksRules.*` (3): the network ID, what of a profile is shown, settings.
- The same tests and `SeppE2e` run without a report under the race detector. It found a race in the SEPP, older than this change: two threads
  built regular expressions at the same time. They are now built at the start.

**Not done (disclosed).**

- Our own NFs do not register an `interPlmnFqdn` yet, so another network finds none of them. Each gets one with its roaming interface.
- An NF does not compare `producerPlmnId` with its own network. A token of another network fails already, as it has another key.
- A partner has one NRF. Only PLMNs are partners, not standalone non-public networks.
- When the SEPP is not used, our NRF does not know where a request comes from and treats it like one of its own network. Use this only
  in a laboratory.
- The other NRF's hint about ignored query parameters is not passed on.

**Rejected alternatives.**

- The AMF asks the other network's NRF directly: the specification has the NRF of the own network in between, which alone can vouch for
  the AMF.
- To trust `requester-plmn-list` in the request: any network could write any value there.
