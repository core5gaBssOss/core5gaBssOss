## ADR-0753: SMF sends the PDU session's DNN and S-NSSAI to the CHF on N40

**Date:** 2026-12-06. **Status:** Accepted. User-approved (2026-12-06, "approve A and B"), after
the v0.3.0 qualification run (ADR-0744) on mastermind-007 found the gap.

**Context.** The SMF's Nchf_ConvergedCharging Create, Update and Release requests carried only
the mandatory ChargingDataRequest fields, subscriberIdentifier and multipleUnitUsage.
`pDUSessionChargingInformation` was "deliberately left unset" (`nfs/smf/src/main.cpp`), from the
time the CHF had no rating engine. The CHF has since scoped prices on request attributes
(ADR-0303): `collect_charging_attributes` (`nfs/chf/src/charging_engine.cpp`) reads `dnnId` and
`sNSSAI` from `pDUSessionChargingInformation.pduSessionInformation`. With the field unset, no DNN
or S-NSSAI reached the CHF on N40, so every DNN- or slice-scoped price was skipped. The
qualification run had to drop its DNN-scoped and time-based prices for that reason.

TS 32.255 table 6.2.1.2.1 lists PDU Session Charging Information (OM) for Create, Update and
Release (presence IUT), with PDU Session Information holding PDU Session ID (M), Network Slice
Instance Identifier (OM; its S-NSSAI, M) and Data Network Name Identifier (M). In
`TS32291_Nchf_ConvergedCharging.yaml`, `PDUSessionInformation` requires `pduSessionID` and `dnnId`;
`NetworkSlicingInfo` requires `sNSSAI`.

**Decision:** The SMF sends `pDUSessionChargingInformation.pduSessionInformation` with
`pduSessionID`, `dnnId` and `networkSlicingInfo.sNSSAI` on Create, Update and Release.

- `smf::pdu_session_charging_information_from` (`nfs/smf/src/pdu_session_charging_info.cpp`)
  builds it from the SM context the SMF stores at CreateSMContext (`pduSessionId`, `dnn`,
  `sNssai`). It returns nothing if `pduSessionId` or `dnn` is missing; no value is invented.
- Create builds it from the CreateSMContext body's own fields; Update uses the copy kept in the
  session's `CpSeidSessionInfo`; Release builds it from the stored SM context.
- No CHF change: the CHF already reads these fields.

**Verified:** `tests/integration/test_smf_pdu_session_charging_info.cpp`,
`SmfPduSessionChargingInfo.*` (5 tests). They serialise a ChargingDataRequest as the SMF sends it,
parse it as the CHF receives it, and apply the CHF's own `charging_scope_matches`: a price scoped
to `dnnId: ims` matches an IMS session and not an internet one, and the reverse; a slice-scoped
price matches the session's S-NSSAI. Built standalone and run: all 5 pass. With the request built
the pre-ADR-0753 way (field unset), 4 fail; the fifth (nothing invented when required fields are
missing) passes either way. `nfs/smf/src/main.cpp` passes a syntax-only compile up to the NGAP
section; this machine's build tree has stale asn1c headers there (ADR-0659), unrelated to this
change. Full build and suites: the PR's CI.

**Rejected alternatives.**

- *Fill every OM field of table 6.2.1.2.1.* The SMF holds no value for several of them (Charging
  Id, User Location Info, UE Time Zone); sending placeholders would be invented content.
- *Send it on Create only, and have the CHF remember it per ChargingDataRef.* The CHF rates every
  Update from that request's own attributes; a CHF-side cache would be a second change in another
  NF, and TS 32.255 lists the field for Update and Release too.
- *Scope prices on PCC rule or rating group only.* Rating group already separates voice from data;
  DNN and slice scoping are separate product shapes the README lists (ADR-0303).

**Limits (disclosed).** Not sent: `chargingId` / `sMFchargingId` (OM; this SMF allocates no
charging id), `userInformation`, `userLocationinfo`, `uetimeZone`, `pduType`, `pduAddress`,
`ratType`, `servingNetworkFunctionID`. Update sends the copy taken at Create, so a mid-session
change of these values (none happens in this build) would not be reflected. Not yet run end to
end; the next qualification run is the first, and needs ADR-0751 for a second slice.
