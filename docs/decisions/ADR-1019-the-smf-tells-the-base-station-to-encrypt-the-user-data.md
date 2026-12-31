## ADR-1019: The SMF tells the base station to encrypt the user data

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** TS 33.501 6.6.1: the SMF gives the gNB the user plane security policy of each PDU session. Ours sent none, so the gNB did what it was set to.

**Decision:** The PDU Session Resource Setup Request Transfer has a Security Indication (TS 38.413 9.3.1.27). The policy is `upSecurity` of the subscription for the DNN (TS 29.503), else the first entry of `up_security` of the SMF with the DNN or `*`. As shipped: encryption required, integrity protection preferred. The uplink rate up to which the integrity can be protected is what the phone said in its request (TS 24.501 9.11.4.7).

**Limits.**

- The encryption itself is done by the phone and the gNB. The simulated gNBs have no radio and encrypt nothing.
- The Security Result of the gNB is not read, and a policy that a target gNB sends in a PATH SWITCH REQUEST is not compared.
- A change of the policy counts from the next session on.
- A session of a visitor, or behind an I-SMF, gets no policy from the home network.
- A session with integrity `REQUIRED` is not refused when the phone can protect 64 kbps only.

**Verified.** `SmfN2SetupTransfer.*`.
