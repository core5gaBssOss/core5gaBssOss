## ADR-1103: A message of a company goes to a group of devices by broadcast

**Date:** 2027-01-02. **Status:** Accepted (point 3 of ADR-1024; it closes a limit of ADR-1101). New in the existing function NEF, no new function.

**Context.** A power company wants to tell 100,000 meters of a town something at once. One SMS for each is slow and expensive. TS 23.247 6.15 sends one message to all of them by broadcast. The NEF had the API (`3gpp-mbs-group-msg`), but only stored what it got, and showed each company the messages of all others.

**Decision.** The NEF carries it out (TS 29.522 V19.8.0 4.4.29.7, TS 23.247 7.5; `nfs/nef/src/group_messages.cpp`).

- **One message is one planned broadcast** (ADR-1101) with one file, and the NEF is its provider. So who pays, the limits and the restart are as there.
- **It is sent when somebody hears it:** the NEF gives the file to the MBSTF after the MBSF said that a base station has the broadcast. The session gets its real time only after the NEF has subscribed to these news, so none is missed, and the answer to the company has the announcement for its devices.
- **Again and again until the end time,** each `group_message_repeat_seconds` (60; 0: once), for devices that slept and for base stations that came later. The file keeps its name and its `ETag`, so a device can see that it has it.
- **The company is told once** for each version of its message: `delStatus` true when the MBSTF took the file while a base station had the broadcast; false when that did not happen until the end time.
- **Another text, area or time** goes out at once and is told again. A deleted message is taken from the air.
- A message has at most `group_message_max_octets` (65,536) and is sent with `group_message_bit_rate` (300 Kbps).
- **Each company sees only its own** messages, and can read how one went for a day after its end.

**Product.** "Message to a group": 2 EUR for each request, rating group 34, cases 284 to 286. Off as shipped (`exposure_charging`). When the operator also charges planned broadcasts and their data (ADR-1097, ADR-1099), these come on top, and each repeat is data.

**Choices where the standard is open.** `extServiceIds` of the broadcast is the external group ID as the company gave it: TS 23.247 says only that the NEF finds the service by it. The service class is the example of TS 29.580 (`urn:oma:bcast:oma_bsc:st:1.0`).

**Rejected alternative.** *Let the MBSTF fetch the message from the NEF.* TS 23.247 allows both. Then the NEF would need an address that gives files without a token, and it would not know when the file was taken.

**Limits.**

- A device does not answer a broadcast. "Delivered" does not say that each device got it.
- The members of the group are not checked: each device in the area that knows the announcement hears it. A message that must stay secret has to be encrypted by the company.
- When the start is more than `establish_before_seconds` of the MBSF away, the announcement is not in the first answer, but in a later GET.
- Areas are tracking areas and cells; a map shape or a postal address gets `MBS_SERVICE_AREA_NOT_SUPPORTED`. `servAreaWithoutMbs` is not told.
- `nrRedCapUeInfo` is refused, by our MBSF. No forward error correction.
- A company without credit gets 201, and then `delStatus` false at the end time.

**Verified.** `GroupMessage.*` with an MBSF of the test. `Broadcast.AMessageReachesAGroup` with the real NRF, NEF, MBSF, MBSTF, MB-SMF, AMF and UPF: both scripted base stations get the message, its repeat and its change, and the company hears of both versions. Not tested with real devices.
