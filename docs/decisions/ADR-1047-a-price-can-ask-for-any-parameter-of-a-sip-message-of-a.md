## ADR-1047: A price can ask for any parameter of a SIP message of a phone

**Date:** 2026-12-31. **Status:** Accepted: part of the user's rule of 2026-12-31 ("All parameters in network protocol should be a chargeable characteristic").

**Context.** ADR-1044 and ADR-1046 reach HTTP operations and NGAP. For calls and messages over the IMS, the phone itself says in SIP (TS 24.229) from which cell it calls, whether it is a video call, with which codec, and how a call was answered.

**Decision:** The P-CSCF takes rules of `told_parameters` for the SIP messages between it and a phone, in both directions.

| Member of a rule | For SIP |
|---|---|
| `operation` | `SIP INVITE` for a request, `SIP INVITE-response` for the answers to it; so for every method |
| `parameter` | `message:/requestUri`, `message:/status`; `message:/<header field>/value` or its parameter, e.g. `message:/P-Access-Network-Info/utran-cell-id-3gpp`; `message:/sdp/<audio, video, ...>/<port, codec, bandwidth>` |
| `subject` | as in ADR-1044, or `ue`: the customer whose phone it is |

- **Who it is** comes from the security association that the registration confirmed, never from the message. The SUPI is read from the private identity that is derived from the IMSI (TS 23.003 13.3). A message from an address without a registration says nothing.
- **Header fields** are those that the SIP stack knows and those of TS 24.229. A misspelt one is refused when the rule is set.
- **Never told**: digests, cookies and what protects the way to the phone (`Authorization`, `Security-Client` and the like). A rule for one is refused.
- Without a rule for a message it is not looked at.

**Not done:**
- The REGISTER that answers the first challenge is not told, since its sender is confirmed only by the 200 (OK). The answer to it and later ones are.
- A private identity that is not derived from an IMSI has no SUPI here; rules about `ue` say nothing for it.
- Of several values of a header field, or several media of one kind, only the first counts. Other bodies than SDP are not read.
- SIP between the CSCFs, and SIP of a visiting subscriber's home network, are not looked at.
- A fact stays until it changes or is forgotten (`forget_after_minutes`): the video codec of the last video call is still there in a later voice call. A price for the kind of a call therefore needs a fact that every call sets.
- NAS and PFCP come next in the same way.

**Rejected alternatives.** *At the S-CSCF*: it sees each request several times, past the application servers, and trusts what the P-CSCF says about the sender. *Only the header fields of 3GPP*: the rule says any parameter.

**Verified:** `ImsSipParameters.*` (`test_ims_sip`), `PcscfToldMessages.ThePrivateIdentityNamesTheCustomer`, and `PcscfToldMessages.ThePriceKnowsTheCellAndTheKindOfACall`: two phones through real P-CSCF, I-CSCF, S-CSCF, HSS and NRF, the CHF scripted, 31 December 2026. Not tried: a price in the real CHF for a real call, IPsec of the kernel, and the load.
