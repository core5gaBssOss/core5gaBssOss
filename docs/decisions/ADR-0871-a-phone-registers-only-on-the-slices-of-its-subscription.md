## ADR-0871: A phone registers only on the slices of its subscription

**Date:** 2026-12-23. **Status:** Accepted. Third and last step of gap SLI-01 of ADR-0860. Builds on ADR-0869 and ADR-0870.

**Context.** The AMF had one slice, 1/000001, fixed in the code. Every phone got it, whatever its subscription said, and
was told nothing about slices. The AMF also ignored the slices a phone asked for.

**Decision.**

- AMF setting `supported_slices`: the slices this AMF serves. Every gNB is told them at NG Setup.
- AMF setting `slice_admission`: `subscription` (default) or `all`. With `subscription` the AMF reads the phone's slices
  from the UDM (`GET /nudm-sdm/v2/{supi}/nssai`, TS 29.503) at each initial registration. This is the first use of N8 by
  the AMF.
- The requested NSSAI is read from the NAS message container of the SECURITY MODE COMPLETE, because it is no cleartext
  IE (TS 24.501 4.4.6).
- Allowed are the requested slices that are both subscribed and served, else the default ones (TS 23.501 5.15.5.2.1). The
  phone is told the allowed, the rejected and, if something was refused or nothing was asked, the configured NSSAI.
- No slice left: REGISTRATION REJECT with cause #62 and the rejected list (TS 24.501 5.5.1.2.5). If the UDM does not answer,
  cause #111: a phone is not let in on slices nobody confirmed.
- Slice admission control (NSACF) is asked for each allowed slice. A full slice is refused alone; cause #69 is used only
  when none is left.
- A session on a slice outside the allowed NSSAI is sent back with cause #90. One without an S-NSSAI gets a default slice.
- The allowed NSSAI is stored with the phone's security context, and is what the gNB gets at reconnection, path switch
  and handover. A handover also names each session's own slice, with its SD.

**Not done (disclosed).**

- A registration update only adds slices. One removed from the subscription or the network stays until the phone
  registers anew, and there is no UE configuration update.
- A slice that NSACF finds full is reported as "not available in the current PLMN": the extended rejected NSSAI with its
  own cause and timer is not sent. The NSACF count is still not lowered at deregistration.
- Slices are the same in every tracking area. Roaming mapping, slice-specific authentication, slice groups and slice
  replacement are not there.
- A gNB that shares no slice with the AMF is still accepted at NG Setup.
- The AMF does not register itself at the UDM (Nudm_UECM), and does not subscribe to changes of the subscription.

**Effect on an existing network.** A subscriber without slices in the UDM can no longer register. Subscribers made by the
provisioning service have them. `slice_admission: all` gives the old behaviour.

**Verified (2026-12-23).**

- `scripts/test/slices-in-containers.sh`: UERANSIM's phone and gNB, all network functions real, two SMFs. The customer has
  slices 1 and 2, the phone asks for 1, 2 and 3: it gets 1 and 2, and one session from each SMF's own address range. Both
  carry traffic.
- `AmfNgapTestGnb.APhoneRegistersOnlyOnSlicesOfItsSubscription` and `.EachSliceReachesItsSmfAndAnUnservedOneIsRefused`: the
  exact answers, including #62, #111, #90 and #91. `AmfSliceAdmission` and `NasCodec` test the decision and the coding.
- Not tried: a commercial phone; handover, path switch and registration update of a phone with two slices; a full
  slice at the NSACF; the load of one more UDM request per registration.

**Rejected alternative.** Letting a phone in on the default slice when the UDM does not answer: the subscription would then
protect nothing exactly when it cannot be checked.
