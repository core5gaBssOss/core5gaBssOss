## ADR-1050: A price can ask for any parameter of a NAS message

**Date:** 2026-12-31. **Status:** Accepted: part of the user's rule of 2026-12-31 ("All parameters in network protocol should be a chargeable characteristic").

**Context.** ADR-1044 and ADR-1046 to ADR-1048 reach HTTP operations, NGAP, SIP and PFCP. What the phone itself asks for and is given (kind of registration, slices, session type, rates) is in NAS (TS 24.501), mostly ciphered inside the NGAP messages.

**Decision:** The AMF takes rules of `told_parameters` for the NAS messages between it and a phone, in both directions, and for the 5GSM messages that it carries between the phone and the SMF.

| Member of a rule | For NAS |
|---|---|
| `operation` | `NAS REGISTRATION-REQUEST`, `NAS PDU-SESSION-ESTABLISHMENT-ACCEPT`: the message's name in TS 24.501, with hyphens |
| `parameter` | `message:/5GS-registration-type`, `message:/Requested-NSSAI/sst`, `message:/Session-AMBR/downlink`: the element's name in the table of the message |
| `subject` | as in ADR-1044, or `ue`: the customer whose phone it is |

- **The layout** of all 57 messages with 435 elements comes from the tables of TS 24.501 V19.8.0 by `tools/nas/gen_messages.py`. A misspelt message or element is refused when the rule is set, also one that the message does not have.
- **A ciphered message** is looked at only after the AMF has deciphered it and its MAC was right. The NAS codec does not know the phone and the NGAP side cannot read the message, so the two meet by the bytes on the wire; at most 2,000 wait.
- **Who it is:** as in ADR-1046. What the first messages say waits until the AMF knows the customer.
- **Never told:** challenges, keys, EAP, the extended protocol options (they may hold a password), and what the customer writes or sends (payload and small data). A rule for one is refused.
- Without a rule for NAS nothing is read twice.

**Not done:**
- Values of more than one octet are hexadecimal, except DNN, slices, the tracking area and the Session-AMBR; QoS rules and timers are therefore not numbers yet.
- Of an NSSAI only the first slice counts.
- A plain message is told as it is: before the security context exists nothing proves who sent it. It counts only for the customer the AMF then accepts.
- UE policy messages (TS 24.501 annex D), SMS and positioning in the payload are not read.
- NAS over a non-3GPP access is read like that of the radio, but this is not tested.

**Rejected alternatives.** *At the SMF for the 5GSM messages*: the AMF has them already, with the customer. *Decipher once more on the NGAP side*: it would need the keys and counters of every phone at the right moment.

**Verified:** `NasJson.*` (`test_nas_json.cpp`), and `AmfToldMessages.ThePriceKnowsWhyAndWhereAPhoneCame` (`test_amf_equipment_check.cpp`): a test phone registers at a real AMF, AUSF, UDM, UDR and NRF, and the scripted CHF gets the registration type, the IMEISV of the ciphered SECURITY MODE COMPLETE and the allowed slice of the ciphered REGISTRATION ACCEPT, 31 December 2026. Not tried: a price in the real CHF for it, and the load.
