## ADR-1065: A customer agrees to be located, or is not

**Date:** 2026-12-31. **Status:** Accepted. Closes the open point "consent" of ADR-1061.

**Context.** Since ADR-1064 an application really learns where a phone is. In many countries the customer must agree first. TS 33.501 annex V keeps the consent in the UDM and UDR. For applications at the edge the NEF enforces it (TS 33.558 5.1.3, TS 29.522 4.4.2). Our UDR held a consent, but nobody could change it, and nobody asked for it before a place was given.

**Decision:**

- **The operator records it.** Screen "Customer consent" with a new right for the back office (`customer_consent:manage`); each change is in the audit trail. Purposes are the five of TS 29.503 `UcPurpose`. Way: console, provisioning (`POST /provisioning/v1/consent`), UDR (`PATCH /oam-provisioning/v1/subscribers/{ueId}/uc-data`). These are our own interfaces; the standard has none for writing it.
- **The NEF enforces it** (`nfs/nef/src/consent.cpp`) when `location_consent.required` is on. It asks the UDM before it takes a subscription to a place, and again before **each** report.
  - `edge_servers` names the edge enabler servers. They need `EDGEAPP_UE_LOCATION`, all others `NW_CAP_EXPOSURE`.
  - Not agreed: 403 `USER_CONSENT_NOT_GRANTED`. An edge server that does not take the news of a consent taken back: 403 `CONSENT_REVOCATION_NOT_SUPPORTED`.
  - Taken back later: the report is dropped, the subscription at the UDM ends, and the AF gets a `ConsentRevocNotif` at its `revocationNotifUri`.
  - The UDM does not answer: the place is not given.
- **EES, ECS, UAE and VAE** (`libs/ue-tracking`) send a `revocationNotifUri`. When a consent is taken back they forget the place and delete the subscription.
- **Off by default.** Whether consent is needed depends on the law of the country, so the operator decides. Nothing recorded means not agreed.
- **The end of a customer:** the consent is deleted with the subscription, so that the next owner of the SIM number has not agreed to anything. The UDR's test data no longer overwrites a recorded consent at each start.

**Not done.**

- The AF learns of a consent taken back at the next report, not at once. The NEF does not subscribe to it at the UDM.
- Changing `location_consent` needs a restart of the NEF.
- The NWDAF does not ask for `ANALYTICS` or `MODEL_TRAINING` here, and nobody asks for `ENERGY`; the operator can only record them.
- No date and no text of what the customer agreed to, except in the audit trail. The customer cannot change it without the operator.
- `get-msisdn` and `verify-msisdn` (ADR-1063) still answer 404.

**Rejected alternatives.** *On by default*: every location service would stop after the update until each customer's consent is recorded. *The consent as a field of the order*: it can change at any time without an order. *Each server checks for itself*: the standard makes the NEF responsible, and one place cannot be forgotten.

**Verified:** `NefLocation.WithoutTheCustomersConsentNobodyLearnsIt` with the real NRF, UDR, UDM, AUSF, PCF, AMF and NEF: an edge server that does not take the news is refused, a consent for another purpose does not count, and a consent taken back before the phone registers stops the report and is told to the application. The console screen opens; it was not used against a running installation yet.
