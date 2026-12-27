## ADR-0916: The NSSFs of two networks work together: N31

**Date:** 2026-12-26. **Status:** Accepted. Reference point N31, step 8 of the N1 to N100 program. Builds on
[ADR-0915](ADR-0915-the-nrfs-of-two-networks-work-together-n27.md).

**Context.** For a home routed session the visited network needs an SMF in the subscriber's network, and that SMF must serve the right
slice there. The visited network does not know the slices of the home network. Its NSSF asks the NSSF there.

**The procedures**, TS 23.502 clause 4.3.2.2.3.3 option 1, steps 1 to 4, and TS 29.531 V19.7.0 clause 5.2.2.2.3 with table 6.1.6.2.11-1
(`TS29531_Nnssf_NSSelection.yaml`).

**Decision.**

- A request with `HOME_ROUTED_ROAMING` and a `home-plmn-id` of another network: our NSSF first checks the slice of this network, then
  asks the home NSSF and passes on its answer, a refusal too. Towards the home NSSF, `sNssai` is the S-NSSAI of the home network.
- As the home network, our NSSF answers partners for home routed sessions only. It names the NRF by `inter_plmn_nrf_api_root`, never by an
  address inside this network. While that setting is empty, partners get a 403.
- Partners cannot use `Nnssf_NSSAIAvailability`.
- The token comes from the home NRF through the own NRF (N27).
- What every roaming function needs is now in `sbi_core/roaming.hpp`: the partner settings, the way through the SEPP, the network that a
  request comes from, and requests with a token of the other network. The NRF uses it too.
- The NSSF now registers its two services at the NRF, and its name for other networks if one is set.

**Verified** on 2026-12-26. `NrfOtherNetworks.*` (5) with two real NRFs, two NSSFs and two SEPPs. The new test covers a home routed
session, local breakout, a slice that the home network does not have, a network without an agreement, a request without `homeSnssai`, and
a partner that asks for something else.

**Not done (disclosed).**

- Our AMF does not ask for home routed sessions yet. That comes with N16, the interface of the two SMFs.
- A subscription to the replacement of a home network's slice (TS 29.531 clause 5.3.2.3.1): our NSSF does not offer slice replacement
  at all.
- The visited NSSF keeps no answer, so it asks the home network for each request.
- `roamingRestriction` and restricted S-NSSAIs per home network are not evaluated.

**Rejected alternative.** To set the home network's slices in the visited NSSF: the specification allows it, but both networks would have
to change their settings together.
