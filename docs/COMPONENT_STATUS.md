# Component status

The complete component list for this project, in scope per `CLAUDE.md` and
`docs/project-context/scope-tier2-tier3.md`, with the build status of each.

- ✅ **Built**: the component's code exists in this repo. It does not mean feature-complete; each
  component's ADRs and `docs/TRACEABILITY.md` record what it covers and what it does not.
- ⚠️ **Partial**: some of the component exists; what is deferred for future implementation is stated.
- 🕒 **Already in Pipeline**: in scope, no code in the repo yet.

**Keep this file current.** When a component is added or its status changes, update its row and the
totals in the same commit.

Last updated: 2026-12-14 (row 46 CAPIF partial and the NF totals, ADR-0794). Before that, 2026-11-27 (rows re-checked against `main` 4182d213; no status changed and no total moved. Since 9022f3a6: NEF, GMLC, AMF, LMF, MFAF, TSCTSF and AAnF send `invalidParams` for the NOTE 1 causes, #74, #84-#89 (ADR-0623, ADR-0634..0639); Provisioning and Product Catalog answer the TM Forum `Error` via `libs/tmf-core`, #66 (ADR-0615), #69 (ADR-0619). Earlier the same day: rows re-checked against `main` 9022f3a6; no status changed and no total moved. Since 2026-11-23: AMF SUPI encoding in the SMSF and callback URIs #56 (ADR-0605); UDSF, NRF and UDM send `invalidParams` for the TS 29.500 Table 5.2.7.2-1 NOTE 1 causes, #63 (ADR-0608), #64 (ADR-0613), #67 (ADR-0614); Roaming Interconnect answers the TM Forum `Error` via `libs/tmf-core`, #65 (ADR-0616). Previously: 2026-11-23, rows re-checked against `main` 3837d995; no status changed and no total moved. Since 2026-11-21: NEF and SMF URL-encoding fixes #55 (ADR-0606) and #57 (ADR-0604); sbi-core `invalidParams` support #58 (ADR-0607); UDR and SEPP send `invalidParams` for the TS 29.500 Table 5.2.7.2-1 NOTE 1 causes, #60 (ADR-0609) and #62 (ADR-0610); the TMF620/632/651/654 swaggers are vendored, #59 (ADR-0611), and the new library `libs/tmf-core` builds the TM Forum `Error`, #61 (ADR-0612), not yet used by any BSS service; the integration-test harness waits for spawned NFs against a sanitizer-scaled deadline, #68 (ADR-0617). sbi-core, tmf-core and the test harness are libraries/tooling and have no row of their own. Previously: 2026-11-21, rows re-checked against `main` d55cc7b0; the SBI-03 PRs #32-#53 and the AUSF URL-encoding fix #54 change conformance, not component status, so no row moved).
Last updated: 2026-12-14 (row 46 CAPIF: Publish and Discover service APIs, ADR-0794 PR 2). Before that, 2026-12-14 (row 46 CAPIF partial and the NF totals, ADR-0794). Before that, 2026-11-27 (rows re-checked against `main` 4182d213; no status changed and no total moved. Since 9022f3a6: NEF, GMLC, AMF, LMF, MFAF, TSCTSF and AAnF send `invalidParams` for the NOTE 1 causes, #74, #84-#89 (ADR-0623, ADR-0634..0639); Provisioning and Product Catalog answer the TM Forum `Error` via `libs/tmf-core`, #66 (ADR-0615), #69 (ADR-0619). Earlier the same day: rows re-checked against `main` 9022f3a6; no status changed and no total moved. Since 2026-11-23: AMF SUPI encoding in the SMSF and callback URIs #56 (ADR-0605); UDSF, NRF and UDM send `invalidParams` for the TS 29.500 Table 5.2.7.2-1 NOTE 1 causes, #63 (ADR-0608), #64 (ADR-0613), #67 (ADR-0614); Roaming Interconnect answers the TM Forum `Error` via `libs/tmf-core`, #65 (ADR-0616). Previously: 2026-11-23, rows re-checked against `main` 3837d995; no status changed and no total moved. Since 2026-11-21: NEF and SMF URL-encoding fixes #55 (ADR-0606) and #57 (ADR-0604); sbi-core `invalidParams` support #58 (ADR-0607); UDR and SEPP send `invalidParams` for the TS 29.500 Table 5.2.7.2-1 NOTE 1 causes, #60 (ADR-0609) and #62 (ADR-0610); the TMF620/632/651/654 swaggers are vendored, #59 (ADR-0611), and the new library `libs/tmf-core` builds the TM Forum `Error`, #61 (ADR-0612), not yet used by any BSS service; the integration-test harness waits for spawned NFs against a sanitizer-scaled deadline, #68 (ADR-0617). sbi-core, tmf-core and the test harness are libraries/tooling and have no row of their own. Previously: 2026-11-21, rows re-checked against `main` d55cc7b0; the SBI-03 PRs #32-#53 and the AUSF URL-encoding fix #54 change conformance, not component status, so no row moved).

## 5G Core, Tier 1: all 13 built

| # | Component | Status |
|---|---|---|
| 3 | SMF | ✅ Built (2026-11-23: SUPI encoded as one path segment in the AMF N1N2MessageTransfer URI, ADR-0604; 2026-11-27: N2 SM information at PDU session establishment, downlink PDR with UE IP and QFI, ADR-0642, merged #93 on 2026-11-30; 2026-12-02: PDU session types IPv6 and IPv4v6 in the control plane (type selection, /64 pool, NAS PDU address), off until configured, ADR-0655, open PR); 2026-12-03: SMF part of the downlink-data paging trigger (buffering on at AN release, Downlink Data Report to N1N2MessageTransfer, N2 SM information on Service Request), not reachable end to end until UPF buffering and the AMF calls exist, ADR-0660, open PR); 2026-12-03: Nsmf_EventExposure PDU_SES_EST/PDU_SES_REL delivered and UPF_EVENT relayed to the UPF's Nupf_EventExposure (one SUPI, no any-UE), ADR-0662, open PR; 2026-12-04: each session's charging Updates sent in order, numbered at send time, ADR-0668; 2026-12-06: PCC rules with service data flows installed -- the IMS voice flow as its own QoS flow, SDF PDRs, QER and per-rating-group URR and charging, ADR-0745, open PR) 2026-12-06: network-requested PDU session modification for new PCC rules from the PCF (N1 command + N2 Modify Request Transfer, N4 SDF PDRs/QER/URR at step 8), ADR-0745 phase 2, open PR; no teardown or reject rollback yet. | 2026-12-06: a mid-session voice flow (ADR-0745 phase 2) is installed on the UPF as a downlink SDF PDR, QER and URR only; its uplink stays on the default uplink PDR until Traffic Endpoints (ADR-0750). 2026-12-06: the PDU session's DNN and S-NSSAI go to the CHF on N40 Create/Update/Release (`pDUSessionChargingInformation`), ADR-0753. 2026-12-12: the PFCP sequence number wraps within its 3 octets (after 2^24 requests no response matched, the v0.3.1 run tail), ADR-0758, open PR. 2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0788, open PR.
| 1 | NRF | ✅ Built (2026-11-27: NOTE 1 answers carry `invalidParams`, ADR-0613; 2026-12-13: heartbeat-expiry sweeper stopped and joined at exit, interval configurable, ADR-0787, open PR) |
| 2 | AMF | ✅ Built (2026-11-27: SUPI encoded as one path segment in the SMSF and smContextStatus URIs, ADR-0605; N1N2MessageTransfer's NOTE 1 answer carries `invalidParams`, ADR-0635; 2026-11-28: NGAP PDU Session Resource Setup Request/Response at PDU session establishment, TS 23.502 4.3.2.2.1 steps 12-15, ADR-0643, merged #95 on 2026-11-30) | 2026-12-01: Namf_EventExposure subscriptions are now notified (registration, deregistration and location reports from the NGAP paths), ADR-0651 (open PR); groupId, PERIODIC and the other event types not yet. 2026-12-02: paging and the AMF part of the network triggered service request (NGAP Paging in the last NR TAI, 202 ATTEMPTING_TO_REACH_UE, stored N1/N2 sent on the Service Request, UE_NOT_RESPONDING failure notification on T3513 expiry), ADR-0656 (open PR); the SMF/UPF downlink-data trigger, the registration-area paging area and paging retransmission not yet. Update 2026-12-03: the NGAP codec is generated with the mouse07410 asn1c fork for standard Aligned PER (ADR-0659, open PR #116). Update 2026-12-04: the Registration Accept goes to the gNB in an NGAP Initial Context Setup Request with KgNB (TS 23.502 4.2.2.2.2 step 21, TS 38.413 8.3.1), so UERANSIM's gNB holds the UE context the PDU session's tunnel needs; not yet on Service Request (ADR-0665, open PR). 2026-12-06: NGAP PDU Session Resource Modify Request/Response relay for a network-requested PDU session modification (TS 23.502 4.3.3.2 steps 4-7), ADR-0745 phase 2, open PR; stock UERANSIM does not handle it. 2026-12-06: further PDU sessions while registered (a UE's IMS session after its internet one) and the uplink NAS COUNT estimated from the received sequence number, TS 24.501 4.4.3.1, ADR-0749; verified end to end with the patched UERANSIM (ADR-0747). 2026-12-07: mobility and periodic registration update (5G-GUTI REGISTRATION REQUEST, TS 23.502 4.2.2.2.2, TS 24.501 5.5.1.3) with a new 5G-GUTI, or reject #9; a TAI list in both Registration Accepts; the downlink NAS COUNT kept across a reconnect; user-plane re-activation (step 17) not yet, ADR-0754, open PR; user plane DEACTIVATED on AN release and re-activated on SERVICE REQUEST and registration update (TS 23.502 4.2.6, 4.2.3.2, INITIAL CONTEXT SETUP with the PDU session list), ADR-0755, open PR. 2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0785, open PR.
| 4 | UPF | ✅ Built (2026-11-29: userspace downlink, N6 to N3 GTP-U with the PDU Session Container, ADR-0645, merged #98; no end-to-end ping yet, see the ADR; the URR counts downlink octets and reports Total, Uplink and Downlink Volume, ADR-0646, merged #100; a userspace N3 uplink on the advertised address, UDP 2152, with Echo Response, ADR-0647, merged #101; the lab still sets up no N6 route; 2026-11-30: lab N6 -- UE pool route, IP forwarding and NAT in the container, ADR-0650, open PR; no ping measured; 2026-12-02: TS 28.552 N3/N6/N4 measurements as metrics, ADR-0654, open PR; no throughput measured) 2026-12-02: the PFCP library (`libs/pfcp-core`) now carries IPv6 and IPv4v6 UE IP Address IEs, ADR-0657 (open PR); the UPF does not read them yet and forwards IPv4 only. 2026-12-03: Nupf_EventExposure USER_DATA_USAGE_MEASURES notified from the URR volumes (one-time/periodic, per session by UE IPv4; nothing reported without a URR or datapath), ADR-0661, open PR. (2026-12-04: XDP session maps 64 -> 262144, one report per quota crossing, ADR-0669); 2026-12-05: pfcp-core has the SDF Filter IE and an IPFilterRule matcher, the UPF does not use them yet, ADR-0745; 2026-12-06: it does now -- every Create PDR/URR/QER decoded, SDF PDRs share the session F-TEID by CHOOSE ID, IPv4 packets classified by PDR precedence, each SDF URR counted and reported under its own URR ID, the SDF QER's QFI on matched downlink G-PDUs, a closed SDF QER gate drops that flow uncounted; SDF QER MBR not enforced, ADR-0745 UPF part, open PR; 2026-12-12: the Session Report Request's PFCP sequence number wraps within its 3 octets, ADR-0759, open PR; 2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0784, open PR) |
| 6 | UDM | ✅ Built (2026-11-27: NOTE 1 answers carry `invalidParams`, ADR-0614; 2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0769, open PR) |
| 5 | PCF | ✅ Built (2026-11-30: SUPI encoded in the UDR sm-data path and the serviceParamData query, ADR-0641, #92; V2X/A2X UE policy, ADR-0551/0555/0563; 2026-12-05: PCC rules per DNN from configuration, the IMS voice rule with its own rating group, ADR-0745) 2026-12-06: N5 AF session media components become PCC rules from operator templates (`media_component_policies`; TS 29.513 not in the repo) pushed to the SMF as an SM policy update, ADR-0745 phase 2, open PR. 2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0768, open PR. |
| 1 | NRF | ✅ Built (2026-11-27: NOTE 1 answers carry `invalidParams`, ADR-0613; 2026-12-13: discovery by `aiot-area-ids`, ADR-0797) |
| 2 | AMF | ✅ Built (2026-11-27: SUPI encoded as one path segment in the SMSF and smContextStatus URIs, ADR-0605; N1N2MessageTransfer's NOTE 1 answer carries `invalidParams`, ADR-0635; 2026-11-28: NGAP PDU Session Resource Setup Request/Response at PDU session establishment, TS 23.502 4.3.2.2.1 steps 12-15, ADR-0643, merged #95 on 2026-11-30) | 2026-12-01: Namf_EventExposure subscriptions are now notified (registration, deregistration and location reports from the NGAP paths), ADR-0651 (open PR); groupId, PERIODIC and the other event types not yet. 2026-12-02: paging and the AMF part of the network triggered service request (NGAP Paging in the last NR TAI, 202 ATTEMPTING_TO_REACH_UE, stored N1/N2 sent on the Service Request, UE_NOT_RESPONDING failure notification on T3513 expiry), ADR-0656 (open PR); the SMF/UPF downlink-data trigger, the registration-area paging area and paging retransmission not yet. Update 2026-12-03: the NGAP codec is generated with the mouse07410 asn1c fork for standard Aligned PER (ADR-0659, open PR #116). Update 2026-12-04: the Registration Accept goes to the gNB in an NGAP Initial Context Setup Request with KgNB (TS 23.502 4.2.2.2.2 step 21, TS 38.413 8.3.1), so UERANSIM's gNB holds the UE context the PDU session's tunnel needs; not yet on Service Request (ADR-0665, open PR). 2026-12-06: NGAP PDU Session Resource Modify Request/Response relay for a network-requested PDU session modification (TS 23.502 4.3.3.2 steps 4-7), ADR-0745 phase 2, open PR; stock UERANSIM does not handle it. 2026-12-06: further PDU sessions while registered (a UE's IMS session after its internet one) and the uplink NAS COUNT estimated from the received sequence number, TS 24.501 4.4.3.1, ADR-0749; verified end to end with the patched UERANSIM (ADR-0747). 2026-12-07: mobility and periodic registration update (5G-GUTI REGISTRATION REQUEST, TS 23.502 4.2.2.2.2, TS 24.501 5.5.1.3) with a new 5G-GUTI, or reject #9; a TAI list in both Registration Accepts; the downlink NAS COUNT kept across a reconnect; user-plane re-activation (step 17) not yet, ADR-0754, open PR; user plane DEACTIVATED on AN release and re-activated on SERVICE REQUEST and registration update (TS 23.502 4.2.6, 4.2.3.2, INITIAL CONTEXT SETUP with the PDU session list), ADR-0755, open PR.
| 3 | SMF | ✅ Built (2026-11-23: SUPI encoded as one path segment in the AMF N1N2MessageTransfer URI, ADR-0604; 2026-11-27: N2 SM information at PDU session establishment, downlink PDR with UE IP and QFI, ADR-0642, merged #93 on 2026-11-30; 2026-12-02: PDU session types IPv6 and IPv4v6 in the control plane (type selection, /64 pool, NAS PDU address), off until configured, ADR-0655, open PR); 2026-12-03: SMF part of the downlink-data paging trigger (buffering on at AN release, Downlink Data Report to N1N2MessageTransfer, N2 SM information on Service Request), not reachable end to end until UPF buffering and the AMF calls exist, ADR-0660, open PR); 2026-12-03: Nsmf_EventExposure PDU_SES_EST/PDU_SES_REL delivered and UPF_EVENT relayed to the UPF's Nupf_EventExposure (one SUPI, no any-UE), ADR-0662, open PR; 2026-12-04: each session's charging Updates sent in order, numbered at send time, ADR-0668; 2026-12-06: PCC rules with service data flows installed -- the IMS voice flow as its own QoS flow, SDF PDRs, QER and per-rating-group URR and charging, ADR-0745, open PR) 2026-12-06: network-requested PDU session modification for new PCC rules from the PCF (N1 command + N2 Modify Request Transfer, N4 SDF PDRs/QER/URR at step 8), ADR-0745 phase 2, open PR; no teardown or reject rollback yet. | 2026-12-06: a mid-session voice flow (ADR-0745 phase 2) is installed on the UPF as a downlink SDF PDR, QER and URR only; its uplink stays on the default uplink PDR until Traffic Endpoints (ADR-0750). 2026-12-06: the PDU session's DNN and S-NSSAI go to the CHF on N40 Create/Update/Release (`pDUSessionChargingInformation`), ADR-0753. 2026-12-12: the PFCP sequence number wraps within its 3 octets (after 2^24 requests no response matched, the v0.3.1 run tail), ADR-0758, open PR.
| 4 | UPF | ✅ Built (2026-11-29: userspace downlink, N6 to N3 GTP-U with the PDU Session Container, ADR-0645, merged #98; no end-to-end ping yet, see the ADR; the URR counts downlink octets and reports Total, Uplink and Downlink Volume, ADR-0646, merged #100; a userspace N3 uplink on the advertised address, UDP 2152, with Echo Response, ADR-0647, merged #101; the lab still sets up no N6 route; 2026-11-30: lab N6 -- UE pool route, IP forwarding and NAT in the container, ADR-0650, open PR; no ping measured; 2026-12-02: TS 28.552 N3/N6/N4 measurements as metrics, ADR-0654, open PR; no throughput measured) 2026-12-02: the PFCP library (`libs/pfcp-core`) now carries IPv6 and IPv4v6 UE IP Address IEs, ADR-0657 (open PR); the UPF does not read them yet and forwards IPv4 only. 2026-12-03: Nupf_EventExposure USER_DATA_USAGE_MEASURES notified from the URR volumes (one-time/periodic, per session by UE IPv4; nothing reported without a URR or datapath), ADR-0661, open PR. (2026-12-04: XDP session maps 64 -> 262144, one report per quota crossing, ADR-0669); 2026-12-05: pfcp-core has the SDF Filter IE and an IPFilterRule matcher, the UPF does not use them yet, ADR-0745; 2026-12-06: it does now -- every Create PDR/URR/QER decoded, SDF PDRs share the session F-TEID by CHOOSE ID, IPv4 packets classified by PDR precedence, each SDF URR counted and reported under its own URR ID, the SDF QER's QFI on matched downlink G-PDUs, a closed SDF QER gate drops that flow uncounted; SDF QER MBR not enforced, ADR-0745 UPF part, open PR; 2026-12-12: the Session Report Request's PFCP sequence number wraps within its 3 octets, ADR-0759, open PR) |
| 5 | PCF | ✅ Built (2026-11-30: SUPI encoded in the UDR sm-data path and the serviceParamData query, ADR-0641, #92; V2X/A2X UE policy, ADR-0551/0555/0563; 2026-12-05: PCC rules per DNN from configuration, the IMS voice rule with its own rating group, ADR-0745) 2026-12-06: N5 AF session media components become PCC rules from operator templates (`media_component_policies`; TS 29.513 not in the repo) pushed to the SMF as an SM policy update, ADR-0745 phase 2, open PR. |
| 6 | UDM | ✅ Built (2026-11-27: NOTE 1 answers carry `invalidParams`, ADR-0614) |
| 3 | SMF | ✅ Built (2026-11-23: SUPI encoded as one path segment in the AMF N1N2MessageTransfer URI, ADR-0604; 2026-11-27: N2 SM information at PDU session establishment, downlink PDR with UE IP and QFI, ADR-0642, merged #93 on 2026-11-30; 2026-12-02: PDU session types IPv6 and IPv4v6 in the control plane (type selection, /64 pool, NAS PDU address), off until configured, ADR-0655, open PR); 2026-12-03: SMF part of the downlink-data paging trigger (buffering on at AN release, Downlink Data Report to N1N2MessageTransfer, N2 SM information on Service Request), not reachable end to end until UPF buffering and the AMF calls exist, ADR-0660, open PR); 2026-12-03: Nsmf_EventExposure PDU_SES_EST/PDU_SES_REL delivered and UPF_EVENT relayed to the UPF's Nupf_EventExposure (one SUPI, no any-UE), ADR-0662, open PR; 2026-12-04: each session's charging Updates sent in order, numbered at send time, ADR-0668; 2026-12-06: PCC rules with service data flows installed -- the IMS voice flow as its own QoS flow, SDF PDRs, QER and per-rating-group URR and charging, ADR-0745, open PR) 2026-12-06: network-requested PDU session modification for new PCC rules from the PCF (N1 command + N2 Modify Request Transfer, N4 SDF PDRs/QER/URR at step 8), ADR-0745 phase 2, open PR; no teardown or reject rollback yet. | 2026-12-06: a mid-session voice flow (ADR-0745 phase 2) is installed on the UPF as a downlink SDF PDR, QER and URR only; its uplink stays on the default uplink PDR until Traffic Endpoints (ADR-0750). 2026-12-06: the PDU session's DNN and S-NSSAI go to the CHF on N40 Create/Update/Release (`pDUSessionChargingInformation`), ADR-0753. 2026-12-12: the PFCP sequence number wraps within its 3 octets (after 2^24 requests no response matched, the v0.3.1 run tail), ADR-0758, open PR. 2026-12-14: `usage_reporting_mode` -- forwards each report as its own interval and re-arms the URR relative to the UPF's reset count, carrying uncharged intervals to the next Update or the Release; default cumulative, flipped only with the CHF change (ADR-0793 stage 2), ADR-0803, open PR.
| 4 | UPF | ✅ Built (2026-11-29: userspace downlink, N6 to N3 GTP-U with the PDU Session Container, ADR-0645, merged #98; no end-to-end ping yet, see the ADR; the URR counts downlink octets and reports Total, Uplink and Downlink Volume, ADR-0646, merged #100; a userspace N3 uplink on the advertised address, UDP 2152, with Echo Response, ADR-0647, merged #101; the lab still sets up no N6 route; 2026-11-30: lab N6 -- UE pool route, IP forwarding and NAT in the container, ADR-0650, open PR; no ping measured; 2026-12-02: TS 28.552 N3/N6/N4 measurements as metrics, ADR-0654, open PR; no throughput measured) 2026-12-02: the PFCP library (`libs/pfcp-core`) now carries IPv6 and IPv4v6 UE IP Address IEs, ADR-0657 (open PR); the UPF does not read them yet and forwards IPv4 only. 2026-12-03: Nupf_EventExposure USER_DATA_USAGE_MEASURES notified from the URR volumes (one-time/periodic, per session by UE IPv4; nothing reported without a URR or datapath), ADR-0661, open PR. (2026-12-04: XDP session maps 64 -> 262144, one report per quota crossing, ADR-0669); 2026-12-05: pfcp-core has the SDF Filter IE and an IPFilterRule matcher, the UPF does not use them yet, ADR-0745; 2026-12-06: it does now -- every Create PDR/URR/QER decoded, SDF PDRs share the session F-TEID by CHOOSE ID, IPv4 packets classified by PDR precedence, each SDF URR counted and reported under its own URR ID, the SDF QER's QFI on matched downlink G-PDUs, a closed SDF QER gate drops that flow uncounted; SDF QER MBR not enforced, ADR-0745 UPF part, open PR; 2026-12-12: the Session Report Request's PFCP sequence number wraps within its 3 octets, ADR-0759, open PR) 2026-12-14: `usage_reporting_mode` "since_last_report" -- reports carry the usage since the last report, thresholds re-applied, quota reduced, Deletion Response carries the remainder (TS 29.244 5.2.2.3.1), via a user-space baseline (kernel counter stays cumulative); default cumulative, ADR-0803, open PR. |
| 6 | UDM | ✅ Built (2026-11-27: NOTE 1 answers carry `invalidParams`, ADR-0614; 2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0769, open PR) |
| 5 | PCF | ✅ Built (2026-11-30: SUPI encoded in the UDR sm-data path and the serviceParamData query, ADR-0641, #92; V2X/A2X UE policy, ADR-0551/0555/0563; 2026-12-05: PCC rules per DNN from configuration, the IMS voice rule with its own rating group, ADR-0745) 2026-12-06: N5 AF session media components become PCC rules from operator templates (`media_component_policies`; TS 29.513 not in the repo) pushed to the SMF as an SM policy update, ADR-0745 phase 2, open PR. 2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0768, open PR. |
| 7 | UDR | ✅ Built (2026-11-23: NOTE 1 answers carry `invalidParams`; Subs To Notify collection GET reachable again, ADR-0609; 2026-12-12: the NRF lifecycle thread is stopped and joined before exit, no more OpenSSL SEGV at SIGTERM, ADR-0757, open PR) |
| 11 | SCP | ✅ Built (2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0783, open PR) |
| 10 | NEF | ✅ Built (2026-11-23: traffic-influence id and UE ids encoded in UDR/UDM URIs, ADR-0606; 2026-11-27: NOTE 1 answers carry `invalidParams`, ADR-0623; 2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0772, open PR) |
| 7 | UDR | ✅ Built (2026-11-23: NOTE 1 answers carry `invalidParams`; Subs To Notify collection GET reachable again, ADR-0609; 2026-12-12: the NRF lifecycle thread is stopped and joined before exit, no more OpenSSL SEGV at SIGTERM, ADR-0757, open PR); 2026-12-14: one bounded PostgreSQL pool (`db_pool_size`) shared by all stores instead of 83 per-store connections, ADR-0800 |
| 8 | AUSF | ✅ Built (2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0767, open PR) |
| 9 | NSSF | ✅ Built (2026-11-29: NSSelection answers 403 SNSSAI_NOT_SUPPORTED and checks NSSAI availability per TA, ADR-0640, #91; 2026-12-12: two replicas run in a kind cluster, registered, discovered and serving through a pod kill; no NFDeregister on SIGTERM, so a deleted pod stays discoverable ~35 s, ADR-0763, open PR; 2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0764, open PR) |
| 12 | BSF | ✅ Built (2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0765, open PR) |
| 8 | AUSF | ✅ Built |
| 9 | NSSF | ✅ Built (2026-11-29: NSSelection answers 403 SNSSAI_NOT_SUPPORTED and checks NSSAI availability per TA, ADR-0640, #91; 2026-12-12: two replicas run in a kind cluster, registered, discovered and serving through a pod kill; no NFDeregister on SIGTERM, so a deleted pod stays discoverable ~35 s, ADR-0763, open PR) |
| 10 | NEF | ✅ Built (2026-11-23: traffic-influence id and UE ids encoded in UDR/UDM URIs, ADR-0606; 2026-11-27: NOTE 1 answers carry `invalidParams`, ADR-0623; 2026-12-14: `Nnef_Authentication` relays UUAA to the USS instead of a fixed 403, ADR-0798) |
| 11 | SCP | ✅ Built |
| 12 | BSF | ✅ Built |
| 13 | CHF | ✅ Built (2026-12-04: CDR sequence-gap check flushes the batch first and runs at Release only, no false gap alarms, ADR-0668; 2026-12-04: batch CDR insert outside the writer lock, short Doris loads logged, ADR-0672; 2026-12-06: every price of an offering is a rating candidate, not only the first, ADR-0752) |
| 13 | CHF | ✅ Built (2026-12-14: optional `usage_settlement_mode` = `sum_of_intervals` settles Release on every Update interval plus its own, retransmissions once, ADR-0804; default `release_figure` unchanged; 2026-12-04: CDR sequence-gap check flushes the batch first and runs at Release only, no false gap alarms, ADR-0668; 2026-12-04: batch CDR insert outside the writer lock, short Doris loads logged, ADR-0672; 2026-12-06: every price of an offering is a rating candidate, not only the first, ADR-0752) |
| 13 | CHF | ✅ Built (2026-12-04: CDR sequence-gap check flushes the batch first and runs at Release only, no false gap alarms, ADR-0668; 2026-12-04: batch CDR insert outside the writer lock, short Doris loads logged, ADR-0672; 2026-12-06: every price of an offering is a rating candidate, not only the first, ADR-0752; 2026-12-13: NRF lifecycle, catalog refresh and CDR retention threads stopped and joined at exit, ADR-0786, open PR) |

## 5G Core, Tier 2: 10 built, 3 partial, 3 already in pipeline

| # | Component | Status |
|---|---|---|
| 14 | NWDAF (AnLF + MTLF) | ✅ Built (2026-11-30: SLICE_LOAD_LEVEL from the NSACF slice counts via the DCCF, statistics only, ADR-0649, open PR, since merged as #104; 2026-12-02: UE_MOBILITY for one SUPI from the AMF location reports via the DCCF, statistics only, ADR-0652, open PR; NETWORK_PERFORMANCE number of UEs per TA from the same reports, ADR-0653, open PR; 2026-12-04: collects OAM performance data per TS 23.288 6.2.3.2 (TS 28.550 jobs, TS 28.532 file reporting) from the SIMULATED OAM source into the `oam_pm` timeline, no analytic reads it yet, ADR-0741, open PR; QOS_SUSTAINABILITY statistics (RAN UE throughput thresholds, subscriptions only) from that SIMULATED OAM data, ADR-0742, open PR; USER_DATA_CONGESTION statistics (user plane, per cell, congestion level from configured throughput bands) from the same data, ADR-0743, open PR; 2026-12-11: UE_COMMUNICATION statistics for one SUPI from the UPF usage reports, collected per subscribed SUPI through the SMF, no predictions, groups or per-application analytics, ADR-0756, open PR) |
| 16 | ADRF | ✅ Built (2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0774, open PR) |
| 15 | DCCF | ✅ Built (2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0775, open PR) |
| 17 | MFAF | ✅ Built (2026-11-27: NOTE 1 answers carry `invalidParams`, ADR-0637) |
| 19 | TSCTSF | ⚠️ Partial: Ntsctsf_QoSandTSCAssistance (AF requested QoS by UE address or GPSI) with PCF-BSF binding registration and NEF GPSI routing (ADR-0498); TSC assistance, time synchronization, ASTI in pipeline (2026-11-27: NOTE 1 answers carry `invalidParams`, ADR-0638; 2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0778, open PR) |
| 18 | NSACF | ✅ Built (2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0770, open PR) |
| 14 | NWDAF (AnLF + MTLF) | ✅ Built (2026-11-30: SLICE_LOAD_LEVEL from the NSACF slice counts via the DCCF, statistics only, ADR-0649, open PR, since merged as #104; 2026-12-02: UE_MOBILITY for one SUPI from the AMF location reports via the DCCF, statistics only, ADR-0652, open PR; NETWORK_PERFORMANCE number of UEs per TA from the same reports, ADR-0653, open PR; 2026-12-04: collects OAM performance data per TS 23.288 6.2.3.2 (TS 28.550 jobs, TS 28.532 file reporting) from the SIMULATED OAM source into the `oam_pm` timeline, no analytic reads it yet, ADR-0741, open PR; QOS_SUSTAINABILITY statistics (RAN UE throughput thresholds, subscriptions only) from that SIMULATED OAM data, ADR-0742, open PR; USER_DATA_CONGESTION statistics (user plane, per cell, congestion level from configured throughput bands) from the same data, ADR-0743, open PR; 2026-12-11: UE_COMMUNICATION statistics for one SUPI from the UPF usage reports, collected per subscribed SUPI through the SMF, no predictions, groups or per-application analytics, ADR-0756, open PR; 2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0782, open PR) |
| 15 | DCCF | ✅ Built |
| 16 | ADRF | ✅ Built |
| 17 | MFAF | ✅ Built (2026-11-27: NOTE 1 answers carry `invalidParams`, ADR-0637; 2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0781, open PR) |
| 18 | NSACF | ✅ Built |
| 19 | TSCTSF | ⚠️ Partial: Ntsctsf_QoSandTSCAssistance (AF requested QoS by UE address or GPSI) with PCF-BSF binding registration and NEF GPSI routing (ADR-0498); TSC assistance, time synchronization, ASTI in pipeline (2026-11-27: NOTE 1 answers carry `invalidParams`, ADR-0638) |
| 20 | EASDF | 🕒 Already in Pipeline |
| 21 | UCMF | 🕒 Already in Pipeline |
| 24 | LMF | ✅ Built (2026-11-27: NOTE 1 answers carry `invalidParams`, ADR-0636; 2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0777, open PR) |
| 22 | SMSF | ✅ Built (2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0771, open PR) |
| 23 | 5G-EIR | ✅ Built (2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0766, open PR) |
| 25 | GMLC | ✅ Built (2026-11-27: NOTE 1 answers carry `invalidParams`, ADR-0634; 2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0776, open PR) |
| 26 | NSSAAF | 🕒 Already in Pipeline |
| 27 | AAnF | ⚠️ Partial: AKMA anchor key, application key, context removal with the AUSF/UDM sides, GPSI, NEF path, roaming check (ADR-0495..0497); service-disable notification in pipeline (2026-11-27: NOTE 1 answers carry `invalidParams`, ADR-0639; 2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0780, open PR) |
| 28 | UDSF | ✅ Built (2026-11-27: NOTE 1 answers carry `invalidParams`, ADR-0608; 2026-12-13: the NRF lifecycle thread is stopped and joined before exit, as the UDR's, ADR-0773, open PR) |
| 29 | SEPP (vSEPP / hSEPP, N32) | ⚠️ Partial: N32-c + N32-f with TLS security (ADR-0491), telescopic FQDN (ADR-0492), PRINS with JOSE-protected forwarding (ADR-0493/0494), certificate-bound N32-c sender and N32-f correlation (ADR-0491), per-PLMN trust anchors (ADR-0529); not built: roaming intermediaries, N32-f keepalive PINGs, TLSCOR OPTIONS, SNDN32F, topology hiding, message filtering, URI_PARAM and multipart protection, replay detection, renegotiation, the N32-f/N32-c certificate PLMN subset check; 2026-11-23: NOTE 1 answers carry `invalidParams` (ADR-0610) |

## 5G Core, Tier 3: all 18 already in pipeline

| # | Component | Status |
|---|---|---|
| 30 | MB-SMF (5MBS) | 🕒 Already in Pipeline |
| 31 | MB-UPF (5MBS) | 🕒 Already in Pipeline |
| 32 | MBSF (5MBS) | 🕒 Already in Pipeline |
| 33 | MBSTF (5MBS) | 🕒 Already in Pipeline |
| 34 | AIOTF (Ambient IoT, TS 23.369) | 🕒 Already in Pipeline |
| 35 | PKMF (ProSe) | 🕒 Already in Pipeline |
| 36 | PAnF (ProSe) | 🕒 Already in Pipeline |
| 37 | SLPKMF (sidelink positioning) | 🕒 Already in Pipeline |
| 38 | IMS AS (Data Channel) | 🕒 Already in Pipeline |
| 39 | MF (Data Channel) | 🕒 Already in Pipeline |
| 40 | MSGin5G | 🕒 Already in Pipeline |
| 41 | MNPF | 🕒 Already in Pipeline |
| 42 | PIN server | 🕒 Already in Pipeline |
| 43 | SEAL | 🕒 Already in Pipeline |
| 44 | SEALDD | 🕒 Already in Pipeline |
| 45 | ADAES | 🕒 Already in Pipeline |
| 46 | CAPIF | ⚠️ Partial: CAPIF core function `nfs/capif` (ADR-0794, 2026-12-14) -- API Provider Management (register, update, deregister) and API Invoker Management (onboard with an OAuth 2.0 credential over server-certificate TLS, update, offboard), CCF-issued client certificates; Publish/Discover service APIs (PR 2), Security and Events (PR 3) in pipeline |
| 46 | CAPIF | ⚠️ Partial: CAPIF core function `nfs/capif` (ADR-0794, 2026-12-14) -- API Provider Management (register, update, deregister) and API Invoker Management (onboard with an OAuth 2.0 credential over server-certificate TLS, update, offboard), CCF-issued client certificates; Publish service API (publish, retrieve, update, unpublish by the APF of the provider domain) and Discover service API (filtered discovery by an onboarded API invoker; the invoker's allowed apiList from published APIs), ADR-0794 PR 2; Security and Events (PR 3) in pipeline |
| 47 | EIF (N110–N114) | 🕒 Already in Pipeline |

## Lawful Interception (TS 33.126 / 33.127 / 33.128)

| # | Component | Status |
|---|---|---|
| 48 | LI-ADMF (with LIPF) | ✅ Built |
| 49 | LI-MDF2 | ✅ Built (2026-12-13: exits promptly on SIGTERM, the keepalive wait ends on shutdown, ADR-0792, open PR) |
| 50 | LI-MDF3 | ✅ Built (2026-12-13: exits promptly on SIGTERM, the keepalive wait ends on shutdown, ADR-0792, open PR) |
| 51 | SIRF (in NRF) | 🕒 Already in Pipeline. TS 33.128 leaves its LI_SI interface "for further study". |
| 52 | IRI-POIs in NFs | ⚠️ Partial: built in AMF, SMF, UDM, SMSF, NEF, CHF and NWDAF |
| 52 | CC-POI in UPF | ⚠️ Partial: the POI exists, but nothing in the UPF datapath calls it |

## Charging and BSS (3GPP + TM Forum SID): all 6 built

| # | Component | Status |
|---|---|---|
| 53 | Online Charging (Gy Diameter CCR/CCA, CAP) in the CHF | ✅ Built |
| 54 | Product Catalog | ✅ Built (2026-11-27: handler errors answer the TMF620 `Error`, ADR-0619; 2026-12-04: `prodSpecCharValueUse.id` optional as in TMF620, ADR-0671) |
| 55 | Balance Management | ✅ Built |
| 56 | Subscriber Management | ✅ Built |
| 57 | Provisioning | ✅ Built (2026-11-27: TMF640 errors via `libs/tmf-core`; the internal order API answers ProblemDetails without a cause, ADR-0615) |
| 58 | Roaming Interconnect | ✅ Built (2026-11-27: handler errors answer the TMF651 `Error`, ADR-0616) |

## Platform and tooling: all 3 built

| # | Component | Status |
|---|---|---|
| 59 | Operator GUI (web + BFF) | ✅ Built |
| 60 | RAN simulator | ✅ Built (2026-12-04: plus a **SIMULATED** OAM performance-data source, `simulators/oam-pm`, for the NWDAF group C analytics: TS 28.550 measurement jobs and TS 28.532 file data reporting, TS 28.552 NG-RAN and GTP delay values generated from config, in a project-defined JSON file that is not the TS 28.550 format, ADR-0740; 2026-12-06: voice test kit, an IMS PDU session on DNN `ims` in the UE config and an RTP-like media generator, `tools/voice-rtp`, simulated media without SIP/IMS signalling, ADR-0745); 2026-12-06: UERANSIM from the project's public AGPL-3.0 fork, v3.3.0 plus a patch: gNB PDU Session Resource Modify, UE network-requested PDU Session Modification Command/Complete, built, not yet run against the core, no uplink QFI marking, ADR-0747, open PR |
| 61 | hello-nf (test/demo) | ✅ Built |

## R19 completeness (ADR-0539): all 25 in pipeline

Added 2026-11-01. Every REL-19 OpenAPI file that no code uses yet is listed, with its owning ADR, in
[`R19_COMPLETENESS.md`](R19_COMPLETENESS.md). The rows below are the components behind those files
that rows 1–61 do not already cover (EASDF, UCMF, NSSAAF, 5MBS, AIOTF, ProSe keys, IMS data channel,
MSGin5G, MNPF, PIN, SEAL, SEALDD, ADAES, CAPIF and EIF are rows 20–47).

| # | Component | Status |
|---|---|---|
| 62 | V2X / A2X in the PCF, AMF, NRF and CHF (TS 29.525, 29.518, 29.510, 32.291) | 🕒 Already in Pipeline (first; the UDM/UDR V2X/A2X subscription data is in), ADR-0540; in progress: PCF increment 1 of 3 (V2X/A2X eligibility, N2 PC5 policy via N1N2MessageTransfer, PLMN change re-provisioning; the A2X N2 policy is deferred for future implementation), ADR-0551; increment 2 of 3 (UDR serviceParamData read and change subscription, V2XP/A2XP in MANAGE UE POLICY COMMAND over N1 UPDP, COMPLETE/REJECT via N1MessageNotify), ADR-0555; increment 3 of 3 in progress (UE POLICY PROVISIONING REQUEST answered with COMMAND or REJECT; after a delivery failure the PCF provisions CON_STATE_CH by UpdateNotify and re-delivers when the UE is CONNECTED; UDR-triggered re-delivery and the N2 PC5 re-send are still to come), ADR-0563 |
| 63 | USS `Naf_Authentication` (UAS, TS 29.255) | 🕒 Already in Pipeline, ADR-0541 (2026-12-14: the NEF is a `Naf_Authentication` consumer and relays UUAA to a configured USS; a USS test double serves it in tests, ADR-0798; no USS NF is shipped) |
| 64 | UAE server (UAS, TS 29.257) | 🕒 Already in Pipeline, ADR-0541 |
| 65 | UAV fields in the AMF and UDM (UAS) | 🕒 Already in Pipeline (the NEF's UUAA and flight assistance are in), ADR-0541 |
| 66 | VAE server (V2X application enabler, TS 29.486) | 🕒 Already in Pipeline, ADR-0542 |
| 67 | `Nadm_Sec` (Ambient IoT, TS 29.369) | 🕒 Already in Pipeline, ADR-0543 |
| 68 | Ambient IoT fields in the NRF, NSSF and CHF | 🕒 Already in Pipeline (the AMF, NEF and UDR AIoT parts are in; 2026-12-13: the NRF discovers AIOTFs by `aiot-area-ids`, all listed areas, ADR-0797; `aiot-device-id`, NSSF and CHF next), ADR-0543 |
| 69 | EES / ECS (edge enablement, TS 29.558, TS 24.558) | 🕒 Already in Pipeline, ADR-0544 |
| 70 | NSCE server (TS 29.435) | 🕒 Already in Pipeline, ADR-0544 |
| 71 | SM and SAn servers (spatial map and anchors, TS 24.550, TS 29.437) | 🕒 Already in Pipeline, ADR-0544 |
| 72 | AIMLE server (TS 29.482, TS 24.560) | 🕒 Already in Pipeline, ADR-0544 |
| 73 | LMS (TS 24.283) | 🕒 Already in Pipeline, ADR-0544 |
| 74 | ETC configuration (TS 24.549) | 🕒 Already in Pipeline, ADR-0544 |
| 75 | SS AADRF (TS 29.549) | 🕒 Already in Pipeline, ADR-0544 |
| 76 | VFL inference `Naf_VFLInference` (TS 29.530) | 🕒 Already in Pipeline, ADR-0544 |
| 77 | HSS `Nhss` services (TS 29.562, TS 29.563) | 🕒 Already in Pipeline, ADR-0545 |
| 78 | GBA BSF (TS 29.309) | 🕒 Already in Pipeline, ADR-0545 |
| 79 | SMS router (TS 29.577) | 🕒 Already in Pipeline, ADR-0545 |
| 80 | IWK-MSC `Niwmsc` (TS 29.579) | 🕒 Already in Pipeline, ADR-0545 |
| 81 | MMTel call control (TS 29.392) | 🕒 Already in Pipeline, ADR-0545 |
| 82 | 5G DDNMF (ProSe, TS 29.555) | 🕒 Already in Pipeline, ADR-0546 |
| 83 | ProSe AF `Naf_ProSe` (TS 29.557) | 🕒 Already in Pipeline, ADR-0546 |
| 84 | SoR AF (TS 29.550) | 🕒 Already in Pipeline, ADR-0546 |
| 85 | OAM management services (TS 28.xxx REL-19 APIs) | 🕒 Already in Pipeline, ADR-0547 (2026-12-04: only a simulated subset of TS 28.550 PerfMeasJobCtrlMnS and TS 28.532 FileDataReportingMnS exists, in the row 60 simulator, ADR-0740; no real OAM producer) |
| 86 | 5G media streaming and data collection (TS 26.xxx REL-19 APIs) | 🕒 Already in Pipeline, ADR-0547 |
| 112 | Network slice management: NSMF role (NSMS_P) and NSSMF role (NSSMS_P), TS 28.531 / 28.541 / 28.532 | 🕒 Already in Pipeline, ADR-0795 (split out of ADR-0547, 2026-12-13) |

Added 2026-11-01 from the mmt-studio-5g6g functionality survey (ADR-0550). Each row is a 3GPP
feature the core does not implement yet; partial ones name what is already in on ADR-0550's table.

| # | Component | Status |
|---|---|---|
| 87 | Non-3GPP access: N3IWF, TNGF, TWIF, W-AGF (TS 23.501 §4.2.8) | 🕒 Already in Pipeline, ADR-0550 |
| 88 | EPC interworking with and without N26 (TS 23.501 §4.3) | 🕒 Already in Pipeline, ADR-0550 |
| 89 | ATSSS multi-access PDU sessions (TS 23.501 §5.32) | 🕒 Already in Pipeline, ADR-0550 |
| 90 | Public Warning System, AMF to CBCF (TS 23.501 §5.16.1) | 🕒 Already in Pipeline, ADR-0550 |
| 91 | Disaster roaming / MINT (TS 23.501 §5.40) | 🕒 Already in Pipeline, ADR-0550 |
| 92 | SNPN and AMF CAG enforcement (TS 23.501 §5.30) | 🕒 Already in Pipeline, ADR-0550 |
| 93 | Network sharing (TS 23.501 §5.18) | 🕒 Already in Pipeline, ADR-0550 |
| 94 | NR satellite access and satellite backhaul (TS 23.501 §5.4.10, §5.43) | 🕒 Already in Pipeline, ADR-0550 |
| 95 | RedCap UEs (TS 23.501 §5.41) | 🕒 Already in Pipeline, ADR-0550 |
| 96 | CIoT optimisations beyond NIDD (TS 23.501 §5.31) | 🕒 Already in Pipeline, ADR-0550 |
| 97 | AMF RACS handling (TS 23.501 §5.4.4) | 🕒 Already in Pipeline, ADR-0550 |
| 98 | Multi-USIM (TS 23.501 §5.38) | 🕒 Already in Pipeline, ADR-0550 |
| 99 | TSN AF, 5G as a TSN bridge (TS 23.501 §5.27, §5.28) | 🕒 Already in Pipeline, ADR-0550 |
| 100 | 5G LAN-type service forwarding in SMF/UPF (TS 23.501 §5.29) | 🕒 Already in Pipeline, ADR-0550 |
| 101 | Emergency services and MPS (TS 23.501 §5.16.4, §5.16.5) | 🕒 Already in Pipeline, ADR-0550 |
| 102 | Mission critical services over 5GS (TS 23.501 §5.16.6; TS 23.289) | 🕒 Already in Pipeline, ADR-0550 |
| 103 | URLLC redundant transmission (TS 23.501 §5.33) | 🕒 Already in Pipeline, ADR-0550 |
| 104 | AMF/SMF support for IAB, NCR, MWAB and femto nodes (TS 23.501 §5.35, §5.47, §5.49, §5.50) | 🕒 Already in Pipeline, ADR-0550 |

## Reference-architecture adoptions

Added 2026-11-07 when ADR-0556..0562 were accepted. Accepting a decision does not build anything:
no code for these rows is in the repo yet, and each ADR records what stays deferred for future
implementation.

| # | Component | Status |
|---|---|---|
| 105 | Kafka event contracts in a schema registry (Apicurio) | 🕒 Already in Pipeline, ADR-0556 |
| 106 | Open Policy Agent, northbound and MCP tool authorisation | 🕒 Already in Pipeline, ADR-0557 |
| 107 | TMF640 Service Activation and TMF664 Resource Function Activation | ⚠️ Partial, ADR-0558. Mapping approved (docs/PROVISIONING_MAPPING.md); TMF640 DTOs generated (ADR-0568); TMF640 `POST /service`, `GET /service`, `GET /service/{id}` built (ADR-0569); `PATCH /service/{id}` built, `inactive` bars packet services at the UDR (ADR-0576); `DELETE /service/{id}` bars an active or inactive Service at the UDR, then removes it (ADR-0585); `/hub` listeners and Service Create/AttributeValueChange/StateChange/Delete events, best effort (ADR-0586). TMF664 is deferred for future implementation (ADR-0572, v0.2.0 item 3) |
| 108 | Debezium change data capture, PostgreSQL to Kafka, for BSS and analytics consumers | 🕒 Already in Pipeline, ADR-0559 |
| 109 | OpenBao for secrets | 🕒 Already in Pipeline, ADR-0560 |
| 110 | Feast feature store for the NWDAF and CHF training sidecars | 🕒 Already in Pipeline, ADR-0561 |
| 111 | MCP server over Streamable HTTP with Keycloak-issued tokens | 🕒 Already in Pipeline, ADR-0562 |

## Totals

| Group | Built | Already in pipeline |
|---|---|---|
| Network functions, Tiers 1–3 | 23 of 47 (+ SEPP, AAnF, TSCTSF, CAPIF partial) | 20 |
| LI functions | 3 complete, 2 partial | 1 (SIRF) |
| Charging/BSS and platform | 9 of 9 | 0 |
| R19 completeness (ADR-0539) | 0 of 25 | 25 |
| mmt-studio-5g6g survey (ADR-0550) | 0 of 18 | 18 |
| Reference-architecture adoptions (ADR-0556..0562) | 0 of 7 (+ TMF640 partial, ADR-0558) | 6 |

The SEPP now carries inter-PLMN SBI traffic over N32 with TLS security or PRINS (application-layer
security). It is partial: the unbuilt N32 items are listed in its row above (REVIEW-5ae0ef1 DOC-01).
