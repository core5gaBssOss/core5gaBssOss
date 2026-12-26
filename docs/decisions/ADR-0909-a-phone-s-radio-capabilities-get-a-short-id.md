## ADR-0909: A phone's radio capabilities get a short ID (UCMF, N55, N56, N57)

**Date:** 2026-12-26. **Status:** Accepted. Reference points N55, N56 and N57, step 8 of the N1 to N100 program.

**Context.** A phone tells the radio node what its radio can do, in up to thousands of octets, each time a node does not know it. The AMF did
not keep this information, so every return from idle cost a new question over the air. With RACS a short ID stands for it, and a function
of its own, the UCMF, knows the meaning of every ID. We had no UCMF; the NEF stored what a manufacturer sent and nobody read it.

**The procedures**, TS 23.501 clauses 5.4.4.1, 5.4.4.1a and 6.2.21; TS 23.003 clause 29.2; TS 24.501 clauses 5.4.4, 9.11.3.68 and 9.11.3.69;
TS 38.413 clauses 8.14.1 and 8.14.3; TS 29.673 (`TS29673_Nucmf_UERCM.yaml`); TS 29.675 (`TS29675_Nucmf_Provisioning.yaml`); TS 29.122
(`TS29122_RacsParameterProvisioning.yaml`).

**Decision.**

- New function `nfs/ucmf`. The same capabilities have one ID for all models. An ID is made of the Version ID and the number of the
  entry; a number is never used twice. The dictionary, the provisionings and the subscriptions are in Valkey, under a user of its own,
  because phones keep their IDs while they are off. Without Valkey the UCMF does not start.
- Another `version_id` ends all IDs of this network. A model in `manufacturer_operation_tacs` has to use its manufacturer's ID. The AMFs are
  told of both.
- The AMF always keeps the capabilities of a registered phone, gives them to the gNB when the phone comes back, and sends the part for paging
  with a page. This needs no UCMF. An initial registration, or a phone that says they have changed, ends them.
- With `radio_capability_ids` on, the AMF gets an ID for a phone that supports RACS and gives it to the phone in a CONFIGURATION UPDATE
  COMMAND. A phone that comes with a known ID is not asked again. An ID that the UCMF does not know is taken from the phone; when the UCMF
  does not answer, the phone keeps it and is registered as before. The AMF then asks each phone for its IMEISV, which names the model.
- With `id_to_gnb` on, gNBs get the ID in place of the capabilities and can ask the AMF what it means. This is a setting: NGAP does not say
  whether a gNB can use an ID, and one that cannot has to reject the message.
- A manufacturer gives its capabilities to the NEF (N56), which passes them on, or to the UCMF itself (N57). Each ID counts by itself.
- NGAP has the octets of the ID "defined in TS 23.003", which defines digits only. We pack them as TS 24.501 does, as TS 29.571 also says for
  the SBI.
- Three more NGAP messages have the concrete container of ADR-0031. This changes nothing on the wire (X.691 clause 10.9).

**Verified** on 2026-12-26.

- `RadioCapabilityId.*`, `UcmfDictionary.*`, `UcmfProvisioning.*` (9 tests) and `AmfPaging.TheRadioCapabilityForPagingGoesWithIt`.
- `RadioCapability.*`, 7 tests with the real NRF, UDR, UDM, AUSF, PCF, UCMF, NEF and AMF: a phone gets an ID and is not asked again; an AMF
  and a UCMF that were restarted still know it; the ID in place of the capabilities, and the question of a gNB; an unknown ID; no UCMF; a
  model that moves to its manufacturer's IDs; what a manufacturer gives, through the NEF and directly.

**Not done (disclosed).**

- No phone and no gNB of others was tried: UERANSIM sends no radio capabilities. The tests use a scripted phone and a scripted gNB.
- 4G capabilities are kept in the UCMF and never made from the 5G ones, and the other way round; there is no MME that would ask for them.
- `racsParam5Gs` is a string "encoded as defined in TS 38.331"; we take it as base64, which no YAML says. `racsParamEps` is kept as is.
- The AMF does not repeat the CONFIGURATION UPDATE COMMAND (T3555). A phone that did not answer gets the ID in its next REGISTRATION ACCEPT.
- A phone whose model moves to its manufacturer's IDs hears of it when it registers next, not at once.
- The ID is not in the messages of a handover or a path switch, nor in the context that goes to another AMF (N14).
- The list of the models is complete in each notification. The list of IDs that the specification has as the other choice is read by the AMF
  and never sent by our UCMF.
- One UCMF only: two would give out the same numbers. Not run in Compose or in Helm.

**Rejected alternatives.** A dictionary in the UDR: the specification has no such data there, and the numbers need one owner. An ID made by
a hash of the capabilities: 11 digits are too few to rule out that two phones share an ID that means something else for each.
