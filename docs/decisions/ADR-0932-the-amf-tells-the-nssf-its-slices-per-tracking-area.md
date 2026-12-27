## ADR-0932: The AMF tells the NSSF its slices per tracking area

**Date:** 2026-12-27. **Status:** Accepted. The user asked for every gap that the outside review of ADR-0931 leads to, in v0.4.0. This is
the first of those that ADR-0931 left open.

**Context.** The NSSF decides by tracking area only when AMFs report to it (TS 23.501 5.15.8, TS 29.531 5.3.2.2). Ours did not, so in our own
network the NSSF always fell back to its catalogue: a session for a slice that no base station there has was allowed.

**Decision.** `nfs/amf/src/slice_availability.cpp`, Nnssf_NSSAIAvailability of N22:

- The slices of a tracking area are those that a gNB there announces (TAI Slice Support List of its NG SETUP REQUEST) and that this AMF has in
  `supported_slices`. Several gNBs of one area are put together. The report names the AMF set.
- PUT when a gNB came or went, DELETE when nothing is left or the AMF ends. A refused or unanswered report is tried again after 5 s.
- The NSSF keeps reports in memory only. So the AMF repeats an unchanged report, by default each 60 s. The NSSF notifies nobody of a report that
  changes nothing.
- It runs on its own thread; no phone waits for it.
- Setting `nssf_slices` (`report_availability`, `refresh_seconds`), on the operator screen too. On in `config/amf.json`, off without the setting.

**Effect on an existing network.** With `smf_selection` "nrf" a PDU session is now refused when no gNB of the tracking area announces its slice.
The slices of the gNBs must be configured as the AMF's are, with the same SD.

**Verified** on 2026-12-27. `AmfSliceAvailability.*` (2), and `AmfSliceAvailabilityE2E.TheNssfKnowsTheSlicesOfAGnbsTrackingArea` with the real NRF, NSSF
and AMF and a gNB over SCTP: slice 2 is refused in the gNB's area and allowed in another; the report goes with the gNB; an NSSF that
starts anew hears it again.

**Not done (disclosed).**

- The AMF does not yet use the list of authorized slices in the NSSF's answer; it only warns when none is authorized. It does not subscribe to changes.
- An area where the gNBs and the AMF have no slice in common cannot be reported (the list needs one entry), so the catalogue decides there.
- Only gNBs count, not an N3IWF or TNGF. RAN CONFIGURATION UPDATE is not handled by this AMF, so changed slices count after the next NG SETUP.
  The Extended TAI Slice Support List is not read.
- An AMF that is killed leaves its report at the NSSF until the NSSF starts anew.
- The AMF does not ask the NSSF at a registration, and does not hand a phone to another AMF (TS 23.502 4.2.2.2.3). That is the next step.

**Rejected alternatives.** To report the AMF's own list for each area: it says nothing about the radio, which is what the report is for. PATCH for
changes: the whole report is small, and PUT also repairs an NSSF that has forgotten it.
