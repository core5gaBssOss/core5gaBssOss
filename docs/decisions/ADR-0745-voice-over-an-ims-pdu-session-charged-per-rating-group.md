## ADR-0745: Voice over an IMS PDU session, charged per rating group; phase 1 starts with the PFCP SDF Filter IE

**Date:** 2026-12-05. **Status:** Accepted (procedure list approved by the maintainer, 2026-12-05,
"approved, ALL phases").

**Context.** The maintainer wants voice exercised in the per-release end-to-end run (ADR-0744), so
the README's "Voice + data bundle" (monetary pooling over a `ratingGroup` array) is tested with real
voice usage. Three things were missing on main:

- The SMF charges every session under one fixed rating group (`kDefaultRatingGroup`), with one PDR
  and one URR per session.
- The PCF returns no PCC rules: `pccRules`, `qosDecs` and `chgDecs` are never set.
- The UPF detects one uplink PDR per session, with no SDF filters (nfs/upf/src/uplink.hpp).

Upstream UERANSIM was also checked, in src/ue/nas/sm/transport.cpp and src/gnb/ngap/session.cpp.
Its UE answers a PDU SESSION MODIFICATION COMMAND with 5GSM STATUS "message type non-existent or
not implemented". Its gNB handles PDU Session Resource Setup and Release only, not Modify. So stock
UERANSIM cannot exercise a network-requested modification.

**Decision.** Voice comes in two phases.

**Phase 1: the voice flow is set up with the session.** Each UE opens a second PDU session on DNN
`ims`. The 5QI 1 voice QoS flow and its own rating group come from the PCF at session
establishment, so no modification is needed.

| # | Procedure | Spec |
|---|---|---|
| 1 | UE-requested PDU Session Establishment, non-roaming | TS 23.502 §4.3.2.2.1 |
| 2 | Npcf_SMPolicyControl_Create returns PCC rules for `ims`: `PccRule.flowInfos`, `QosData` (5QI 1) and `ChargingData.ratingGroup`. The rules come from PCF configuration. | TS 29.512 §4.2.2 |
| 3 | PFCP session setup: one PDR with an SDF filter and one URR per PCC rule | TS 29.244 §5.2.1A, §5.2.2, §8.2.5 |
| 4 | UPF classifies packets by the SDF filter | TS 29.244 §5.2.1A |
| 5 | Per-rating-group usage reported to the CHF | TS 32.255 §5.2.2.2; TS 32.291 `MultipleUnitUsage` |
| 6 | Test kit: the `ims` session in UERANSIM, voice-like UDP traffic, and a voice + data offering | none |

**Phase 2: per-call voice.**

| Procedure | Spec |
|---|---|
| AF session with required QoS | TS 23.502 §4.15.6.6; TS 29.514 §4.2.2 and §4.2.4 |
| PCF-initiated SM Policy Association Modification | TS 23.502 §4.16.5.2; TS 29.512 §4.2.3 |
| Network-requested PDU Session Modification | TS 23.502 §4.3.3.2; TS 24.501 §6.3.2; NGAP PDU Session Resource Modify |
| Patch to the project's UERANSIM fork (GPL-3.0): the UE and gNB handle the modification | none |

**This change, the first part of phase 1.** `libs/pfcp-core` gains:

- the SDF Filter IE (type 23, TS 29.244 §8.2.5): encoding and decoding of FD, TTC, SPI, FL and BID;
- a parser and matcher for the Flow Description it carries.

The Flow Description is an IPFilterRule. TS 29.514 (FlowDescription) defines it per RFC 6733 §4.3,
encoded per TS 29.214 §5.3.8. TS 29.244 points to TS 29.212 §5.4.2. Neither TS 29.212 nor TS 29.214
is in this repository. The parser therefore implements the RFC 6733 grammar restricted to the form
a 3GPP flow description uses:

- `permit out`;
- a protocol number or `ip`;
- `any`, `assigned` or an IPv4 address with an optional mask;
- optional port lists and ranges.

It refuses everything else rather than guess, as listed under limits below. A filter is written as
for downlink. An uplink packet matches it with source and destination swapped, per §8.2.5 for
bidirectional filters.

**Rejected alternatives.**

- *Voice by network-requested modification in phase 1.* Stock UERANSIM rejects it, so phase 1 would
  wait on a simulator patch. That path is phase 2.
- *Charging voice under the same rating group as data.* The voice + data product is rated per
  rating group, so this would not test the product.
- *A hand-written N7 shape.* `SmPolicyDecision`, `PccRule`, `QosData` and `ChargingData` are all
  generated from TS29512_Npcf_SMPolicyControl.yaml.

**Limits of this change.**

- **Address families:** IPv4 only. IPv6 addresses in a flow description are refused.
- **Refused filter forms:**
  - `!` negation;
  - the RFC 6733 options (`frag`, `established` and the rest);
  - SMMII ((S)RTP multiplexed media) on decode.
- **Not yet used:** no NF uses the IE until the SMF and UPF parts of phase 1 land.

**Verified.** `tests/conformance/test_pfcp_sdf_filter.cpp`, 7 tests, pass under ASan and UBSan:

- `PfcpSdfFilter.FlowDescriptionOnlyIsFlagsSpareThenLengthPrefixedText`;
- `EveryOptionalFieldRoundTripsInFigureOrder`;
- `TruncatedValuesAndSmmiiAreRefused`;
- `PfcpIpFilterRule.ParsesProtocolAddressesMasksAndPortRanges`;
- `FormsOutsideTheSupportedSubsetAreRefusedNotGuessed`;
- `AVoiceFilterMatchesRtpBothWaysAndNotOtherTraffic`;
- `PrefixMaskAndAnyMatchAsTheyShould`.

**Update 2026-12-05, part 2: the PCF's PCC rules per DNN.**

- **Configuration:** `config/pcf.json` gains `dnn_policy_decisions`, a list of `{dnn, smPolicyDecision}`.
  - The fragment has the YAML's `SmPolicyDecision` shape, limited to `pccRules`, `qosDecs` and `chgDecs`.
  - On Npcf_SMPolicyControl_Create and Update for that DNN, the PCF adds them to its decision, next
    to the default session rule.
- **Checks at startup** (`nfs/pcf/src/dnn_policy.cpp`). Each map is keyed by its id, per the YAML's
  map descriptions. Each entry must parse as the generated type. Every `refQosData` / `refChgData`
  must name a decision in the same fragment. Any other fragment key is refused. A failed check
  stops the PCF at startup instead of being ignored at the first Create.
- **Shipped configuration**, which is lab data:
  - rule `ims-voice-media` on DNN `ims`, precedence 10;
  - flow `permit out 17 from any 5004 to assigned`, BIDIRECTIONAL;
  - QoS: 5QI 1, GBR and MBR 128 Kbps each way, ARP 2;
  - charging: rating group 2, online, VOLUME. Data stays on the SMF's rating group 1.
- **Limits:**
  - The rules are static per DNN. There is no per-subscriber or per-call decision yet; that is
    phase 2.
  - The SMF does not act on the rules until the next part.
- **Verified:**
  - `tests/conformance/test_pcf_dnn_policy.cpp`, 4 tests, pass locally under ASan and UBSan:
    `TheVoiceRuleAndItsDecisionsReachTheImsDecisionOnly`, `AbsentConfigurationGivesNoRules`,
    `BadConfigurationIsRefusedWithAReason`, `TheShippedPcfConfigurationParses`.
  - `PcfIntegration.ImsSmPolicyCarriesTheConfiguredVoicePccRule` runs against the real PCF binary,
    in CI.

**Update 2026-12-06, part 3: the SMF installs the PCC rules.**

- **Mapping** (`nfs/smf/src/pcc_flows.cpp`). Each PCC rule with `flowInfos` in the SmPolicyDecision
  becomes one SDF flow. Its QoS comes from the one `refQosData` (5QI, ARP, GBR, MBR) and its rating
  group from `refChgData`. The QFI is 5QI & 0x3F, or the lowest free value if the default flow
  already has it.
- **NAS** (TS 24.501 8.3.2.1): the PDU Session Establishment Accept carries one more QoS rule per flow
  (rule id 2 + index, the PCC rule's precedence, a packet filter per flow description). It also
  carries the flow's QoS flow description (IEI 0x79).
- **N2**: PDU Session Resource Setup Request Transfer lists the flow as a second QoS flow, with its
  GBR QoS information. The setup is rebuilt from the SM context on re-activation, so the flow
  survives an AN release.
- **N4** (TS 29.244 5.2.1, 5.4.2), at Session Establishment:
  - uplink PDR 10 + index: Access, the PCC rule's precedence, the UE address as source, one SDF
    Filter per flow description, and the QFI. It forwards with FAR 1.
  - QER 10 + index: QFI and MBR.
  - URR 10 + index, only when the CHF granted the rating group, with the session URR's 90% threshold
    rule.
  - The default PDR and the SDF PDRs ask for one F-TEID by CHOOSE ID 1 (8.2.3; CH = bit 3, CHID =
    bit 4, the Choose ID octet after the flags), so all flows share the session's one N3 tunnel.
- **Downlink PDRs**: PDR 20 + index (Core, the UE address as destination, FAR 2) are added to the
  Session Modification that first installs the downlink FAR, and sent once (`sdfDownlinkInstalled`
  in the SM context).
- **Charging** (TS 32.290/32.291):
  - The Nchf_ConvergedCharging Create asks for units per rating group: the default rating group 1
    plus each online flow's.
  - Grants are read by `ratingGroup`, not by position.
  - A Usage Report is charged to its URR's rating group, and its URR is re-armed. A URR the session
    does not know is logged and not charged.
  - At release, every Usage Report in the Session Deletion Response goes into the final Release, one
    MultipleUnitUsage per rating group.
- **Fail closed.** If a flow is charged online and the CHF granted it no units, its QER closes the
  gate both ways. Its PDR still matches first, so the media is dropped, not carried uncounted.
- **Refused, not guessed.** A rule this SMF cannot install is logged, and the session goes ahead with
  its default flow only. Such rules include no `flowInfos`, a flow description outside the parser's
  subset, a missing 5QI, a bad bit rate, a precedence above 255, or more than 8 flows.
- **Limits:**
  - The UPF does not yet classify by SDF filter. That is P1-B, a separate PR, so voice media is not
    counted on its own rating group end to end until that PR lands.
  - The flows are fixed at establishment. Adding or removing them mid-session (PCF UpdateNotify,
    network-requested PDU Session Modification) is phase 2.
  - An offline-only flow (`online` false) gets no URR, so its usage is not reported separately.
  - IPv6 sessions have no UE IP Address IE in the PDRs (ADR-0655), so the SDF filters alone separate
    the flows.
- **Verified:**
  - `tests/conformance/test_smf_pcc_flows.cpp`, 10 tests, pass locally under ASan and UBSan:
    `BitRateFollowsTs29571Pattern`, `TheImsVoiceRuleBecomesAGbrFlowWithItsRatingGroup`,
    `QfiAvoidsTheDefaultFlow`, `NasRuleAndFlowDescriptionCarryTheFlow`,
    `EstablishmentIesHaveTheUplinkSdfPdrQerAndRatingGroupUrr`, `NoGrantForTheRatingGroupMeansNoUrr`
    (with the closed gate), `DownlinkPdrUsesTheDownlinkFarAndTheUeAsDestination`,
    `StoredFlowsRoundTrip`, `RulesTheSmfCannotInstallAreRefusedNotGuessed`,
    `PfcpFTeid.ChooseIdIsBit4AndTheOctetAfterTheFlags`.
  - `SmfVoiceSdfFlow.ImsSessionCarriesTheVoicePccRuleAsAnSdfPdrAndQer` runs the real SMF and PCF
    against a scripted UPF. It checks PDR 10 with its SDF filter, the shared CHOOSE ID F-TEID, and QER
    10 with the gate closed (no CHF in the test). It runs in CI only: no local build of this tree.
  - `nfs/smf/src/main.cpp` passes a syntax-only compile with the build's flags. The full SMF build
    and the other SMF integration tests run in CI.

**Update 2026-12-06 (UPF part): service data flow PDRs inside a session.** The UPF now takes every
Create PDR, Create URR and Create QER of a request, not only the first (TS 29.244 V19.6.0 7.5.2.2,
7.5.2.4, 7.5.2.5), in `nfs/upf/src/sdf_classifier.{hpp,cpp}` (pure logic) and `main.cpp`:

- A Create PDR carrying SDF Filter IEs (8.2.5) is an SDF PDR; the first Create PDR without one is
  the session's default PDR, and the session's URR and QER are the first ones no SDF PDR references.
  With no SDF PDR in the request every selection is the first IE, as before, so a single-PDR session
  is handled byte for byte as it was.
- CHID (8.2.3): an uplink SDF PDR whose F-TEID is a CH request with the same CHOOSE ID as the default
  PDR gets the session's F-TEID, and a Created PDR of its own with it (Table 7.5.3.1-1: present when
  the UP function was requested to allocate a local F-TEID for the PDR). The CHOOSE ID is read with
  pfcp-core's `decode_f_teid_choose_id`.
- Classification (5.2.1): per session, SDF rules sorted by precedence (lower value wins); only rules
  with a precedence value below the default PDR's can match, since the default PDR matches every
  packet. Uplink packets are matched with `pfcp_core::matches_uplink`, downlink with
  `matches_downlink`, against the IPv4 5-tuple of the T-PDU.
- Counting and reports: a matched packet counts against its SDF PDR's URR, not the session URR. A
  threshold or quota crossing sends a Session Report Request with that URR ID (once each, as for the
  session URR); Update URR with an SDF URR ID re-arms that URR; Session Deletion Response carries a
  Usage Report for each SDF URR as well as the session URR.
- Downlink: a G-PDU matched to an SDF PDR is sent with its QER's QFI in the PDU Session Container.
- Gate Status (8.2.7) of the SDF PDR's QER is enforced: a packet matched to an SDF PDR whose QER
  has that direction's gate closed is dropped and not counted, on every userspace path (the XDP
  ring-buffer consumer and the N3 socket uplink, the TUN downlink) -- classified before it is
  forwarded. The XDP program had already counted a dropped uplink T-PDU for the TEID; userspace
  gives those octets back to the session URR too. This is what makes the SMF's fail-closed rule
  work (an SDF flow charged online with no units granted by the CHF has both gates closed; the
  SMF part of this ADR states its basis -- TS 32.290 is not in `specs/` here, so the UPF part does
  not cite a clause). An Update QER with an SDF QER's ID updates that QER (its Gate Status and QFI), not
  the session QER. An SDF Create QER without a decodable Gate Status (mandatory, Table 7.5.2.5-1) is
  installed with both gates closed rather than left open.
- The XDP program is unchanged: it keeps the per-TEID uplink counter, which therefore also counts
  the SDF octets; userspace subtracts the uplink octets the SDF URRs took from it before checking or
  reporting the session URR.

What is enforced, and what is not (disclosed):

- Classified: IPv4 only, on the userspace paths (the XDP ring-buffer consumer and the N3 socket for
  the uplink, the TUN reader for the downlink). Not matched: IPv6 packets, ToS/traffic class, SPI,
  flow label, ports of non-first IP fragments.
- Not enforced per SDF PDR: the SDF QER's MBR, and any GBR (QFI and Gate Status are the SDF QER
  fields used). The session QER's gates and uplink MBR (in XDP) still apply to every packet of the
  TEID, voice included. A closed SDF gate is enforced in userspace, so a dropped uplink packet has
  already crossed the XDP program (and its session MBR token bucket) before it is dropped.
- The XDP program's own usage-report event for the session URR fires on the uncorrected per-TEID
  count; userspace re-checks with the corrected count, so no early report is sent, but the kernel
  event is consumed.
- An uplink SDF PDR asking for an F-TEID of its own (CH without CHID, another CHOOSE ID, or an
  uplink SDF PDR in a Session Modification) is not supported: one N3 tunnel per session. At
  establishment it is logged and left out (no Created PDR); in a modification the request is
  rejected rather than acknowledged with the PDR missing.
- SDF URR reports reach the SMF only when the session also has a session URR (the report address is
  stored with it). The SMF's voice sessions always carry one when charged online.
- An Update QER with a QER ID that is neither an SDF QER nor the session's is still applied to the
  session QER (unchanged; the session QER ID is not cross-checked).

**Verified.** `tests/integration/test_upf_sdf_classifier.cpp` (in `upf_datapath_internal_tests`),
8 tests, built from the Create PDR shape the SMF sends (`nfs/smf/src/pcc_flows.cpp`): parsing with
CHID, the default PDR not being an SDF rule, voice matching both ways while other traffic falls to
the default PDR, an SDF PDR below the default precedence never matching, per-URR threshold then
quota once each with the kernel-counted uplink tracked, URR/QER parsing, the IPv4 5-tuple, and
`AClosedSdfQerGateDropsThatFlowBothWays` (a Create QER with both gates closed: the voice flow is
gate-closed both ways, other traffic is not, dropped kernel octets are given back, Update QER with
the SDF QER ID reopens the uplink only). They fail without this change (the module and, for the
gate test, `QerInfo::gate` / `Match::gate_closed` do not exist before it). Run locally under ASan and UBSan
with the rest of `upf_datapath_internal_tests` (47 tests, all pass, g++ build of the target's sources); the `upf` binary's own sources were syntax-checked,
not linked, locally (CI builds and links it). No end-to-end voice packet has been sent through the
UPF yet: that is the test kit's job (phase 1, part C).
