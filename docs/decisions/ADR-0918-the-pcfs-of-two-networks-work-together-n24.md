## ADR-0918: The PCFs of two networks work together: N24

**Date:** 2026-12-26. **Status:** Accepted. Reference point N24, step 8 of the N1 to N100 program. Builds on
[ADR-0555](archive/ADR-0555-pcf-v2xp-a2xp-ue-policy-delivery-over-n1-adr-0551-increment.md),
[ADR-0563](ADR-0563-pcf-v2x-a2x-ue-requested-policy-provisioning-and-pcf.md) and
[ADR-0915](ADR-0915-the-nrfs-of-two-networks-work-together-n27.md).

**Context.** A phone in another network keeps the rules of its own operator, for example for V2X. The visited network's PCF does not have
them. Until now our PCF treated a visitor like its own subscriber: it asked its own UDM and UDR, which do not know the visitor.

**The procedures.** TS 23.502 clauses 4.16.11 to 4.16.13 with TS 29.525 V19.7.0 clauses 4.2.2 to 4.2.5, in particular 4.2.2.2.1.0
(`TS29525_Npcf_UEPolicyControl.yaml`): create, update, update notification and deletion of a UE policy association between two PCFs.

**Decision.**

- As the visited PCF: for a visitor from a partner network, our PCF opens an association at the home PCF and takes over its triggers. It
  leaves out what only concerns the AMF. A UE policy message of the home network goes to the UE through the AMF, with a transaction number
  (PTI) of our own. The UE's answers and requests go back with the home network's number, and so does the news that the UE could not be
  reached.
- As the home PCF: policies for our subscriber go to the visited PCF instead of the AMF, and always for our own PLMN.
- When the home PCF gives no answer, the visitor's association still stands, without home policies. Our own UDR is not asked.
- Partners reach their own associations only. Everything else in the PCF answers them with 403 or 404.
- The callback address for partners is built from the new setting `inter_plmn_fqdn` and the PCF's port. The partner settings are the ones
  of the NRF and the NSSF.

**Verified** on 2026-12-26. `NrfOtherNetworks.AVisitorGetsTheUePoliciesOfItsHomeNetwork`: two real PCFs, NRFs and
SEPPs of networks 001-01 and 001-02. The test is the UE, the visited AMF, and the UDM and UDR at home. It covers a new policy, the UE's
request and its answer, a UE that cannot be reached and comes back, a service that partners may not use, and the deletion.

The test found an older mistake: when an AMF reported a trigger, our PCF took it as the list of triggers that it wants reported. It now
keeps its own list, for the UE policies and for the AM policies.

**Not done (disclosed).**

- Our AMF does not open UE policy associations by itself yet. The test plays the AMF.
- Our PCF has V2X and A2X policies only, so partners get no URSP and no ANDSP from it. As the visited PCF it passes on any kind.
- The policy for the gNB (`n2Pc5Pol`) is neither sent nor passed on between networks.
- When the AMF reports later that a UE was not reached, all open numbers of that UE are reported, not only the one concerned.
- The associations are in the memory of the PCF and are gone after its restart.
- AF guidance for the visited network (`vpsUePolGuidance`), and the SM policies of a session with local breakout.

**Rejected alternative.** To pass the home network's PTI on unchanged: simpler, and safe as long as our PCF sends visitors nothing of its
own, but the specification asks for a new one.
