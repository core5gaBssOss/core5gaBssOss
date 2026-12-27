## ADR-0925: The DCSF decides which data channels a call may have, from the user's data at the HSS, N72

**Date:** 2026-12-27. **Status:** Accepted. Reference point N72, step 8 of the N1 to N100 program.
Builds on [ADR-0920](ADR-0920-the-network-sees-the-data-channels-of-a-call-an-ims.md) (the IMS AS that sees data channels).

**Context.** The IMS AS saw the data channels of a call, but nobody decided whether the user may have them. TS 23.228 V19.8.0 AC.4: when a
user without the service asks for a data channel, the IMS AS discards that part and the call goes on.

**The procedures.** TS 23.228 AC.3 and AC.7.1; TS 29.175 V19.7.0 5.2.2.2 (session events to the DCSF) and 5.3.2.2 (its instructions);
TS 29.562 V19.6.0 5.3.2.2.8, 5.3.2.7.2 and 5.3.2.7.3 (repository data at the HSS, N72).

**Decision.**

- **A new function, `nfs/dcsf`.** For each offer it reads the user's data at the HSS and rejects the media that they don't cover. It keeps
  nothing itself.
- **The HSS keeps repository data**, one entry per public identity and service indication, with the sequence numbers of TS 29.328 6.1.2.1.
  The first ones come from its settings.
- **What the data say is ours**, because 3GPP leaves it open: `bootstrap`, `allApplications` and `applications`. A right that isn't there
  is a no. The operator sets them at the HSS, or an application writes them over N72.
- **The IMS AS holds the INVITE** (or a later offer) until the DCSF has answered. It finds the DCSF at the NRF or in its settings, and the
  DCSF finds it by the instance ID in the `User-Agent` header (TS 29.500 5.2.2.2).
- **Fail closed.** No DCSF, an error, no answer in `dcsf_answer_time_ms` or a queue that is full: the call goes on without data channels.
  The same holds for SCTP media that don't follow TS 26.114, and for an offer in a response, which the DCSF isn't asked about.
- A refused media description stays in its place with port 0, as RFC 3264 8.2 removes a stream, so the answer still fits the offer.
- Channels that are open already aren't asked about again when a phone refreshes the session.
- `data_channel_control: false` at the IMS AS gives the behaviour of ADR-0920: it watches only.

In `TS29175_Nimsas_SessionEventControl.yaml` the map `streams` has a `DcEndpoint` for each stream, though its description says `DcStream`.
The YAML is followed, with an empty object for each stream ID. For repository data that isn't there, TS 29.562 5.3.2.7.2 stores any
sequence number and TS 29.328 takes only 0; the HSS follows TS 29.562.

**Verified** on 2026-12-27.

- `HssIms.RepositoryData`: a real NRF and HSS; creation, change, sequence numbers, size, the list, deletion and each refusal.
- `ImsControl.*`, `ImsChannels.*`, `ImsDcsf.*` and `DcsfRights.*`: the held offer, port 0, a cancelled offer, a second offer, a refresh.
- `PcscfCall.TheDcsfDecidesByTheUsersDataWhichDataChannelsACallMayHave`: a call over the real IMS core. The user may have one application of
  two, and the called phone gets the other one with port 0. After a change of her data over N72 it gets both. When the called user has no
  data, both are gone and the call goes on.
- `PcscfCall.AnAfIsToldOfADataChannelInACall`: the events of ADR-0920 with the DCSF's consent.

**Not done (disclosed).**

- No media function (MF) and no data channel application repository: no channel ends in the network, and a phone loads no application from
  the DCSF. So the only instruction is `REJECT_MEDIA`; the others get 501.
- The IMS AS reports offers only (`SESSION_ESTABLISHMENT_REQUEST`, `MEDIA_CHANGE_REQUEST`), not what becomes of them.
- Repository data are in the HSS's memory: after a restart it has those of its settings. Nobody is notified of a change, alias identities
  don't share data, and every consumer of the API may write every service indication.
- A change of the data counts from the next offer; open channels stay.
- A message with SCTP media inside a multipart body is refused with 415.
- UERANSIM has no data channels, so the phones of the tests are SIP programs of ours. Not tested with a DCSF or IMS AS of another vendor.

**Rejected alternatives.** The IMS AS reads the rights itself over N71: TS 23.228 AC.3 allows it for its own data, but the decision about
applications is the DCSF's. Delete the media description from the offer: the answer would then not match the caller's offer.
