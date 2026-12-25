## ADR-0907: A phone is authenticated for a slice by the slice's owner (N58, N59)

**Date:** 2026-12-26. **Status:** Accepted. Reference points N58 and N59, step 8 of the N1 to N100 program.

**Context.** A subscription can say that a slice needs an authentication of its own (`requiredAuthnAuthz`): the owner of the slice, for
example a company, decides who may use it. The AMF did not read this and gave the slice to everyone who had it in the subscription.

**The procedures**, TS 23.502 clauses 4.2.9.2 (authentication), 4.2.9.3 (again, on the network's wish) and 4.2.9.4 (the owner takes the
slice back), with 4.2.2.2.2 step 25; TS 24.501 clauses 5.4.4, 5.4.7 and 4.6.2.4; TS 29.526 (`TS29526_Nnssaaf_NSSAA.yaml`); TS 29.561
clause 16 (RADIUS towards the AAA server); RFC 5176 for the Disconnect-Request.

**Decision.**

- New function `nfs/nssaaf`. It carries the EAP messages between the AMF and the AAA server of the slice. `slices` names the AAA servers and
  the file with each shared secret; the next server is asked when one does not answer.
- An Access-Accept counts as a success only with an EAP success in it, after at least one exchange. An answer that the shared secret did not
  make is ignored.
- The AMF registers the phone with the slices that need no such check. The others are pending until the owner's answer; then the phone gets
  a CONFIGURATION UPDATE COMMAND. The radio station is told the allowed slices with the same message.
- When every slice waits, the phone is registered without one ("NSSAA to be performed"), and the radio station gets the phone's context with
  the first slice.
- When no slice is left, the phone is deregistered with cause #62.
- When the AAA server does not answer, the slice stays pending. The AMF asks again after `retry_seconds`, when it next hears the phone.
- A phone that does not support the procedure does not get the slice, nor does anyone while `slice_authentication.enabled` is off. It is
  off in the shipped configuration, as an AAA server is needed first.
- When the owner takes the slice back, the NSSAAF asks the UDM for the AMF of the phone (N59) and tells it. The AMF ends the sessions in the
  slice at the SMF (5GSM cause #29) and tells the phone, or tells it later when it is idle.
- The NSSAAF finds the AMF's callback at the NRF, where the AMF registers it as a default notification subscription.
- The UDM takes a public number in the two GETs of the AMF registration. It and the AMF answer 500, not 404, when the lookup itself
  fails: a 404 would let the NSSAAF tell the owner that the slice is gone.

**Found on the way.** `slice_from_json` of the AMF refused an SST that a generated type had held, as a signed number. The UDM counted in a
metric that was gone already when it stopped. Two AUSF tests did not wait for the UDM's registration.

**Verified** on 2026-12-26, with a scripted phone, gNB and AAA server: `Nssaaf.*` (6 tests), `SliceAuthentication.*` (7 tests, with the real
NRF, UDR, UDM, AUSF, PCF, SMF, AMF and NSSAAF) and `AmfSliceAdmission.AllowedRejectedAndConfiguredSlices`.

**Not done (disclosed).**

- No phone but the test's: UERANSIM does not support the procedure. No AAA server on the market was tried.
- The AMF accepts a notice to authenticate again, but the NSSAAF never sends one: AAA servers can only take a slice back here.
- `reauthNotifUri` and `revocNotifUri` of the AMF's request are not used.
- `Nnssaaf_AIW` (N83) is not offered. Diameter towards the AAA server is not built.
- Slices are checked one after another. A new initial registration checks them again.
- Over the N3IWF or the TNGF a phone is refused when all its slices wait.
- The state of the checks (`nssaaStatusList`) does not go to a new AMF (N14).
- A slice that the NSACF refuses after the check is told as "not available in the PLMN".
- It needs `slice_admission` "subscription". Without `udm_registration` a phone that has no slice left is not deregistered.
- Logins under way are in memory: one replica. Not run in Compose or in Helm.

**Rejected alternatives.** The AMF speaking RADIUS itself: the specification has the NSSAAF for it, and the AMF would need every owner's
secret. Allowing the slice when the AAA server is silent: the owner decides, not a failure.
