## ADR-0870: The AMF chooses the SMF by slice and data network

**Date:** 2026-12-23. **Status:** Accepted. Second step of gap SLI-01 of ADR-0860; the gap stays open. Builds on
ADR-0869.

**Context.** Every session went to the one SMF in the AMF's configuration. When that SMF could not be reached, the
phone got no answer. The NSSF had no caller, and its slices were fixed in the code.

**Decision.**

- AMF setting `smf_selection`: `configured` (default, as before; TS 23.502 4.3.2.2.3.2 allows it) or `nrf`.
- With `nrf`, the AMF asks the NSSF (`nssf_base_url`) for the slice's NRF, and that NRF for the SMFs that serve the S-NSSAI,
  DNN and tracking area. Without an NSSF address it asks its own NRF. The SMF with the lowest priority value, then
  the lowest load, is used; if it does not answer, the next one. Answers are kept for their `validityPeriod`.
- The AMF keeps the whole address of each SM context, so later messages, handover and release go to the right SMF.
- A request that reaches no SMF goes back to the phone in a DL NAS TRANSPORT (TS 24.501 5.4.5.3.1 case e): cause #91
  when the slice has SMFs but not for this DNN, else #90. This also holds for `configured`.
- NSSF setting `network_slices`: the network's slices, each with an optional NSI ID and NRF.

**Not done (disclosed).**

- Registration: the AMF still allows one fixed slice, does not read the subscribed slices, and sends the phone no
  allowed or rejected NSSAI. So a session on a slice the phone may not use is refused only if nobody serves it.
- The subscribed DNN list is not checked, which is the other reason for cause #91.
- The NRF ignores `nsi-list`. A request without S-NSSAI or DNN is still dropped.
- TLS checks the SMF's name or IP address in its certificate. The lab's certificates carry service names, so with
  `nrf` between containers the SMF's certificate needs its address. The SMF cannot register an FQDN yet.
- `load` counts only if an SMF reports it; ours does not.

**Verified (2026-12-23).** `AmfNgapTestGnb.EachSliceReachesItsSmfAndAnUnservedOneIsRefused`: real AMF, NSSF, NRF, AUSF, UDM, UDR
and PCF, a simulated gNB and phone, and two stand-in SMFs. Two slices reach their own SMF, the release of the radio reaches
each session's own SMF, and the phone gets #91 and #90. `AmfSmfSelection` tests the order and the address. The other
AMF and NSSF tests pass. Not tried: two real SMFs, UERANSIM, handover with a selected SMF.

**Rejected alternative.** `nrf` as the default: existing installations would need new certificates first.
