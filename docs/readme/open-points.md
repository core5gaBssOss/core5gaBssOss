[← README](../../README.md)

<h2 align="center">3GPP specification open points and deferred items</h2>

Places where the specifications leave a choice open or do not say what an implementation must do.
Each entry records what this project does instead and the ADR with the reasoning.

| Open point or deferred item | Specs read | What this project does | ADR |
|---|---|---|---|
| No mapping from a PCF SM Policy Association release cause (TS 29.512 `SmPolicyAssociationReleaseCause`) to the 5GSM cause of the PDU SESSION RELEASE COMMAND the SMF sends (TS 24.501 6.3.3.2) | TS 23.502 4.3.4.2, 4.16.6; TS 29.512 4.2.3.3, 5.6.3.23; TS 24.501 6.3.3.2 | `INSUFFICIENT_RES` -> #26 "insufficient resources"; every other value -> #36 "regular deactivation" | [ADR-0523](../decisions/archive/ADR-0523-ue-and-pcf-requested-pdu-session-release-ts-23-502-4-3-4-2.md) |
| The 5G loss-of-connectivity reasons (6-9) in `MonitoringEventReport.lossOfConnectReason` are conditioned on the "Loss_of_connectivity_notification" feature; values 0-5 are EPC-only | TS 29.522 4.4.2; TS 29.122 5.3.4 | The NEF always reports 6-9 (the only values that apply to 5GC), with or without the feature | [ADR-0527](../decisions/archive/ADR-0527-nef-monitoring-notifications-as-ts-29-122.md) |
| The Subject DN / SAN contents of an inter-PLMN SEPP certificate (where its PLMN-ID is) are delegated to GSMA FS.34, not a 3GPP specification | TS 33.501 13.1.2; TS 33.310 6.1.3c.5.3.1; TS 23.003 28.2 | PLMN-IDs are read from dNSName SANs under `5gc.mnc<MNC>.mcc<MCC>.3gppnetwork.org`, the TS 23.003 SEPP FQDN form (as TS 33.310's inter-SNPN profile does) | [ADR-0529](../decisions/archive/ADR-0529-sepp-per-plmn-trust-anchors-on-n32-ts-33-501-13-1-2-sec-01.md) |
| The SoR protection cause for a CounterSoR about to wrap is spelled `COUNTER_WRAP` in the application-error table and "COUNTER-WRAP" in the procedure text | TS 29.509 j60 5.3.2.2.1, table 6.2.7.3-1 | The AUSF sends `COUNTER_WRAP`, the table's spelling (user decision) | ADR-0534 |
| In the Requested UE policies IE of a UE POLICY PROVISIONING REQUEST, TS 24.577 §5.3.2.2b and TS 24.587 §8.3.2 disagree on how the A2X indicator (A2XI) separates PC5 from Uu policies | TS 24.577 5.3.2.2b; TS 24.587 5.3.2, 8.3.2 | A2XI=1 is read as a request for both: the PCF sends both A2X PC5 and A2X Uu parameters in the MANAGE UE POLICY COMMAND | [ADR-0563](../decisions/ADR-0563-pcf-v2x-a2x-ue-requested-policy-provisioning-and-pcf.md) |

<h2 align="center">Capability-completeness closure of deferred items</h2>

Alongside the phase plan, an ongoing effort closes real deferred items found by comparing this project
against free5GC's and open5GS's own actual source (not just their docs) — every change is real,
live-verified, and tracked as its own ADR rather than just unit-tested. NRF, AMF, SMF, AUSF, PCF,
UDM, CHF, and UPF have each closed multiple real procedure/resource items deferred for future implementation this way (N2 handover,
5G ProSe authentication, TS 32.298 CDR encoding, the full PFCP Association lifecycle, and more).

Full section (moved verbatim, links adjusted for the new location): [`docs/CAPABILITY_GAP_ANALYSIS.md`](../CAPABILITY_GAP_ANALYSIS.md#capability-completeness-deferred-item-closure-moved-from-readmemd).
