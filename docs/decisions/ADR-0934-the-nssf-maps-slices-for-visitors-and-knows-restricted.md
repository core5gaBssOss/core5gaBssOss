## ADR-0934: The NSSF maps slices for visitors and knows restricted slices and slice groups

**Date:** 2026-12-27. **Status:** Accepted. The user asked for every gap that the outside review of ADR-0931 leads to, in v0.4.0. This closes
the ones ADR-0931 listed for the NSSF itself.

**Context.** A visitor's registration was decided as if its slices were ours, and a request to map its slices got a 403. `restrictedSnssaiList`,
Network Slice Simultaneous Registration Groups (NSSRG) and Network Slice AS Groups (NSAG) were not there. While building this we found a fault:
the requested slices were compared with the network's catalogue only, not with the subscribed slices that the AMF sends along
(TS 23.501 5.15.5.2.1 (B)).

**Decision.**

- **Subscription.** A requested S-NSSAI that is not subscribed goes to `rejectedNssaiInPlmn`. A phone that asks for nothing gets its default ones.
- **Visitors** (TS 23.501 5.15.6). Setting `slice_mappings`: for each partner network, which S-NSSAI of ours stands for which of theirs. S-NSSAIs
  with a standard value (SST 0 to 127, no SD) that the setting does not name are used as they are. Used for a registration, a UE configuration
  update, `requestMapping` and a PDN connection; the answer has `mappedHomeSnssai`. If the phone's own mapping names another home slice, the
  requested S-NSSAI is refused.
- **Restrictions** (TS 29.531 6.2.6.2.5). Setting `slice_restrictions`: slices that phones of one, several or all partner networks may not use,
  everywhere or in tracking areas and ranges. AMFs are told in `restrictedSnssaiList`, one item for each network, so no optional feature is
  needed. The NSSF itself applies them in every selection with a `home-plmn-id`.
- **NSSRG** (TS 23.501 5.15.12). The Allowed NSSAI is of one group: the one that keeps most slices. The others are in no rejected list; the phone
  gets a Configured NSSAI. That one has only slices with all groups of the default ones, unless the phone knows NSSRGs or the UDM says otherwise.
  The AMF decides by the same rule, from `additionalSnssaiData` and `suppressNssrgInd` of the UDM, and sends both to the NSSF.
- **NSAG** (TS 23.501 5.15.14). NSAGs that AMFs report are kept, returned for authorized slices, and told for a phone that supports them.
- Both settings are on the operator screen of the NSSF and empty by default.

**Verified** on 2026-12-27. `NssfSelection.*`, `NssfRestrictions.*`, `NssfNsag.*` (44 `Nssf*` conformance tests), `AmfSliceAdmission.*`,
`AmfReallocation.TheNssfHearsBothTheRequestAndTheSubscription`. With real NFs:
`NrfOtherNetworks.TheVisitedNssfGetsTheSliceOfAHomeRoutedSessionFromTheHomeNssf` (a visitor's registration, its mapping, a restricted area) and
`NssfTargetAmfIntegration.APhoneThatKnowsNsagsIsToldThem`.

**Not done (disclosed).**

- Our AMF does not yet serve visitors, so the visitor part is tried with test requests, not with a phone.
- The AMF treats every phone as one that does not know NSSRGs and gives it no NSSRG information.
- The AMF does not read NSAGs from the base station and does not send them to the phone. Other AMFs can use this part of the NSSF.
- NSSRGs of a subscriber are set in the UDR's data; the provisioning API and the subscriber screen do not have them.
- Where a rule meets only a part of a reported range of tracking areas, the AMF is told the restriction for the whole range.
- Not in the NSSF: `targetNssai`, `targetAmfServiceSet`, `nrfAmfSet`, `allowedNssaiOtherAccess`.

**Rejected alternatives.** `homePlmnIdList` and `roamingRestriction` in the answer: only AMFs with the feature ONSSAI may get them, and a list for
each network says the same. To refuse a visitor without a mapping: the standard values need no agreement.
