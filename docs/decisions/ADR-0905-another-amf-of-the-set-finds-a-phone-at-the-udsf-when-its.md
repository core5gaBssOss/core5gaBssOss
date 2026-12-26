## ADR-0905: Another AMF of the set finds a phone at the UDSF when its AMF is gone (N18)

**Date:** 2026-12-26. **Status:** Accepted. Reference point N18, step 8 of the N1 to N100 program.

**Context.** The UDSF was built (ADR-0400 to ADR-0402) and no NF stored anything there. With N14 (ADR-0903) a phone can change its AMF only
while the old one still answers. When an AMF died, its phones had to register again and lost their PDU sessions.

**The procedures**, TS 23.501 clauses 5.21.2.2.1 and 5.21.2.3 (AMF removal and failure with a UDSF); TS 29.598 Nudsf_DataRepository
(create or update a record, search with retrieval, delete by filter), `TS29598_Nudsf_DataRepository.yaml`.

**Decision.**

- Setting `context_backup` of the AMF, off as shipped. With it the AMF keeps one record per registered phone at the UDSF, found by SUPI or
  5G-GUTI. It is written about 200 ms after a change, once for several changes, and again when the phone goes idle.
- The context in it is what N14 transfers. It is encrypted with AES-256-GCM and bound to the SUPI. `kek_file` holds the key, the same at
  every AMF of the set. The UDSF and its store never see KAMF.
- A phone whose 5G-GUTI is of another AMF of the same set is looked up there when the old AMF does not answer or does not know it, but not
  when the old AMF refuses the request. So is a phone of this AMF that its own store no longer has.
- The rest is as in ADR-0903. The phone must prove itself with its own keys before anything changes.
- The downlink NAS COUNT goes on above every COUNT the phone can have seen: the COUNT the AMF reserves (ADR-0873) and 32 more.
- An AMF deletes only a record that it wrote itself, so an old AMF cannot delete the record of the phone's new AMF. A record that is not
  renewed for `ttl_seconds` goes by itself.
- A UDSF that does not answer never delays a phone: writes wait and are repeated every 5 s.

**Verified** on 2026-12-26: `AmfUeContextBackup.*`; end to end with real AMFs and a real UDSF (`LossOfAmf.*`): the AMF is killed, and another
one of its set, or one with its GUAMI and an empty store, accepts the phone with its PDU session; a forged request is refused; no key is
readable in the record; the record goes with the phone's deregistration.

**Not done (disclosed).**

- A record can be up to about 200 ms old. A phone that sent more than 255 NAS messages since the last copy has to register again.
- Somebody who recorded a phone's latest messages could replay one to the new AMF while its copy is older than that message.
- Only a phone that comes back with a registration update keeps its sessions. One that only has data to send comes with a SERVICE REQUEST.
  The new AMF rejects it with cause #9, so the phone registers from the beginning and loses its PDU sessions. To serve it, the AMF needs
  the look-up in that procedure too, and a CONFIGURATION UPDATE COMMAND with a new 5G-GUTI.
- The other NFs are not told of the new AMF before the phone comes back, so nobody can page it until then.
- One thread writes the records. Its rate under load was not measured.
- The UDSF is a setting, not found at the NRF. The Helm chart does not mount the key.
- Not run with the phone simulator, in Compose or in Helm.
- Only the AMF uses the UDSF.

**Rejected alternatives.** One Valkey for the whole set: it ties the AMFs of a set to one vendor's store. The context in clear at the UDSF:
its operators could read every phone's keys.
