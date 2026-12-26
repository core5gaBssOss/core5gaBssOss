## ADR-0910: Public warnings reach the phones of an area (CBCF, N50)

**Date:** 2026-12-26. **Status:** Accepted. Reference point N50, step 8 of the N1 to N100 program.

**Context.** An authority that warns of a flood or an earthquake needs all phones of an area to show it, registered or not. The path is
CBCF, AMF (N50), gNB (N2). We had no CBCF. Our AMF took such a message, answered `N2_INFO_TRANSFER_INITIATED` and sent nothing to any gNB:
a wrong answer: nobody would have been warned, and nobody would have known.

**The procedures**, TS 23.041 clauses 9A.2.1 to 9A.2.3, 9.1.3.5, 9.3.24, 9.3.51 and 9.4; TS 23.038 clauses 5 and 6; TS 38.413 clauses 8.9.1
to 8.9.4 and 9.2.8; TS 29.518 clauses 5.2.2.4.1.3, 5.2.2.4.2.2 and 5.2.2.4.4.3 (`TS29518_Namf_Communication.yaml`).

**Decision.**

- New function `nfs/cbcf`. It offers no 3GPP service and uses that of the AMF. 3GPP leaves the interface for the authorities open (TS
  23.041 clause 3.4), so `/cbcf/v1/warnings` is ours: [`docs/operations/public-warnings.md`](../operations/public-warnings.md). The
  certificate of the connection says who asks, and only the names in `cbe_names` may warn. An unknown attribute is refused: a misspelled
  `area` must not become a warning for the whole network.
- The CBCF finds all AMFs at the NRF and works towards a state: each AMF has every current warning and every cancel. What an AMF did not
  take is tried again, and AMFs do not wait for each other. The warnings are in Valkey; without it the CBCF does not start.
- A message code rests for 24 hours after a warning, the time in which phones take the same number for the same message (TS 23.041 clause
  8.2).
- An update goes out before the text of before is cancelled, so that the area is never without a warning. Every warning has the Concurrent
  Warning Message Indicator, because one without it ends all others of the cell.
- A gNB that reports a restart gets all current warnings again, that gNB only, with the broadcasts that are left.
- The AMF sends to the gNBs of the tracking areas, to the gNBs in a list, or to all. For this it now keeps the ID and the Supported TA List
  of each gNB from its NG SETUP REQUEST. It says which tracking areas it does not know, and that a subscription for the answers is missing.
  A message that it cannot read, or that is not the one in the JSON part, gets an error with the NAMF cause.
- What the gNBs answer goes to the CBCF one by one, and a warning shows the cells that broadcast it.
- A new subscription of an NF for the same information takes the place of its earlier one, because the CBCF renews them all the time.
- Six more NGAP messages have the concrete container of ADR-0031. This changes nothing on the wire (X.691 clause 10.9). The codec is in
  `libs/ngap-core`, for the CBCF and the AMF.

**Verified** on 2026-12-26.

- `CbcfPages.*`, `CbcfNgap.*`, `CbcfWarnings.*` (11 tests): the alphabets, pages and padding; the messages; numbers; update, end and
  restart.
- `PublicWarning.*`, 6 tests with the real NRF, AMF and CBCF and two scripted gNBs: only the gNBs of the area get a warning; update, cancel
  and end; a gNB, an AMF and the CBCF that start again; who may not warn; what the AMF refuses.
- `AmfIntegration.AmfStatusChangeSubscribeAndNonUeN2Transfer`: a warning without its message is an error now. It got 200 before.

**Not done (disclosed).**

- No phone has shown a warning: UERANSIM has none of these messages. The gNBs of the tests are scripted, and no gNB of others was tried.
- A gNB that joins an AMF while a warning is on air gets it only when it sends a PWS RESTART INDICATION.
- The AMF does not take a RAN CONFIGURATION UPDATE, so changed tracking areas count from the next NG SETUP.
- No ng-eNBs, since our AMF has none; no PWS-IWF for the CBC of a 4G network; no signature in ETWS notifications (Warning Security
  Information) and no Warning Area Coordinates.
- After a PWS FAILURE INDICATION the cells leave the list; nothing is sent again until the gNB reports a restart.
- The trace record for the OMC (TS 23.041 clause 9.1.3.5.2) is a line in the AMF's log. The AMF does not put the answers of several gNBs
  together.
- One CBCF only: two would give out the same numbers. No operator screen to send a warning, only one for the settings. Not run in Compose
  or in Helm. Its interface has no separate limit for each authority.
- The other classes of N2 information that belong to no phone, such as NRPPa, still get `N2_INFO_TRANSFER_INITIATED` and go nowhere.

**Rejected alternatives.** The warning interface inside the AMF: a network has several AMFs and one number for each warning. Warnings
without the Concurrent Warning Message Indicator as a setting: a second warning would silently end the first. A list of allowed addresses
for the authorities: a certificate is harder to borrow.
