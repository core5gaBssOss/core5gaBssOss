## ADR-1046: A price can ask for any parameter of an NGAP message

**Date:** 2026-12-31. **Status:** Accepted: part of the user's rule of 2026-12-31 ("All parameters in network protocol should be a chargeable characteristic").

**Context.** ADR-1044 reaches what HTTP operations carry. What the radio says, such as why a phone connects, its cell or why a connection ends, is in NGAP messages (TS 38.413) between gNB and AMF.

**Decision:** The rules of `told_parameters` can name a message of another protocol. The first is NGAP, at the AMF.

| Member of a rule | For a message |
|---|---|
| `operation` | `NGAP` and the name of the message, e.g. `NGAP InitialUEMessage` |
| `parameter` | `message:` and a JSON pointer of names of TS 38.413, e.g. `message:/RRCEstablishmentCause` or `message:/UserLocationInformation/userLocationInformationNR/tAI/tAC` |
| `subject` | as in ADR-1044, or `ue`: the customer whose phone it is |

- **All names come from the ASN.1 module.** `tools/ngap/gen_message_names.py` makes the table of messages and information elements; values are read by the descriptors that the codec already has. No parameter needs code of its own. CI compares the table with the module.
- **Values**: a PLMN is `999-70`, an S-NSSAI the name of the slice, an enumeration its name, other octets and bits are hexadecimal.
- **Both directions.** What the AMF sends is looked at as well.
- **The first message of a phone** comes before the AMF knows who it is. Its values wait (16 messages at most) and are told when the phone is known. They belong to the phone's connection, not to its RAN-UE-NGAP-ID, so the next phone with that ID never gets them.
- **A wrong rule is refused** when it is set: a message or element that does not exist, or `ue` at an HTTP operation.
- Without a rule for a message nothing is decoded twice.

**Not done:**
- 73 of the messages in the module cannot be read by this codec (ADR-0031), such as LOCATION REPORT and SECONDARY RAT DATA USAGE REPORT. A rule for one is refused.
- Extensions of an element (`iE-Extensions`) and newer elements than those of the module (V17.9) are not named.
- Only the message and its element are checked, not the rest of the pointer: a wrong member says nothing, as an absent one does.
- NAS (what the phone itself says) and PFCP come next in the same way; SIP is ADR-1047.
- A phone that arrives by handover is known only when its work has been handled; until then values wait.

**Rejected alternatives.** *A function per parameter*: 287 elements and no end. *The JSON encoding (JER) of the ASN.1 compiler*: it would write the elements as undecoded octets, since the containers are patched, and make the codec larger for all users.

**Verified:** `NgapNames.*`, `ToldParameters.AMessageOfAnotherProtocolIsToldInTheSameWay` and `AmfToldMessages.ThePriceKnowsWhyAndWhereAPhoneCame` (a registration over real SCTP and a real NRF), 31 December 2026. The last one found that the AMF told a SUCI as the customer, and that no function got a token for telling (ADR-1044). Not measured: the load of reading each message for a rule.
