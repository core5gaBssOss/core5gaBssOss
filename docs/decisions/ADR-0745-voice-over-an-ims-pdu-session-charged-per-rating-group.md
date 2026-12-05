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
