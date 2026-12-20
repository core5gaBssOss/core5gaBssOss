## ADR-0818: The AMF indicates IMS voice over PS and the SMF delivers P-CSCF addresses

**Date:** 2026-12-19. **Status:** Accepted (user-approved 2026-12-19, "approved, start the HSS and AMF/SMF voice support now").

**Context.** Voice so far (ADR-0745) is RTP on an IMS-DNN PDU session, with no IMS. For a UE to use
IMS voice over NR (VoNR), the 5GC must tell it two things, and did neither:

- that IMS voice over PS sessions is supported (TS 23.501 V19.8.0 5.16.3.2), in the 5GS network
  feature support IE of REGISTRATION ACCEPT (TS 24.501 V19.8.0 9.11.3.5);
- where the P-CSCF is (TS 23.501 5.16.3.4), in the Extended protocol configuration options (EPCO)
  IE of PDU SESSION ESTABLISHMENT ACCEPT (TS 24.501 9.11.4.6, TS 24.008 V19.5.0 10.5.6.3A).

This is step 2 of the VoNR work. The HSS, the CSCFs and per-call QoS over N5 are the other steps
(ADR-0545).

**Decision.**

| NF | Behaviour | Configuration |
|---|---|---|
| AMF | IE 0x21 with IMS-VoPS-3GPP = 1 in the REGISTRATION ACCEPT of initial, mobility and periodic registrations, between the TAI list and the PDU session status (table 8.2.7.1.1). Left out when not supported: the UE reads that as all bits zero (8.2.7.8). | `ims_voice_over_ps_3gpp` (bool, env `AMF_IMS_VOICE_OVER_PS_3GPP`), default false |
| SMF | When the UE's request carries container 000CH (P-CSCF IPv4 Address Request) and the DNN is the IMS DNN, the Accept gets an EPCO IE with one 000CH container per configured address, after the QoS flow descriptions (table 8.3.2.1.1). | `pcscf`: `{"dnn": "ims", "ipv4_addresses": []}`, at most three addresses; a malformed entry stops the SMF at startup |

Both ship switched off: `false` and an empty list. There is no P-CSCF yet, and TS 23.501 5.16.3.2
lets the AMF indicate support only when the network can provide IMS voice.

**Disclosed simplifications.**

- The indication is one operator setting for the whole AMF. It is not per registration area, and the
  UE's capabilities, its HPLMN and the NG-RAN Voice Support Match Indicator (TS 23.502 4.2.8a) are
  not considered.
- The AMF does not send the "Homogeneous Support of IMS Voice over PS Sessions" indication to the
  UDM (TS 23.501 5.16.3.3).
- P-CSCF addresses are IPv4 only and locally configured: no IPv6 (container 0001H), no discovery
  through the NRF.
- Emergency services, EPS fallback and voice over non-3GPP access stay indicated as not supported.
- The lab routes N6 for the `internet` pool (10.45.0.0/16, ADR-0650) only. The `ims` pool
  (10.46.0.0/16) needs the same before a UE can reach a P-CSCF.

**Verified.** Unit tests: `SmfPcscfEpco.*` (6 tests: every IE format before the EPCO, the two-octet
length containers, malformed input, the encoded octets, configuration errors) and
`NasCodec.RegistrationAcceptCarriesImsVoiceOverPsOnlyWhenSupported`. No UE has used either IE yet:
the end-to-end check comes with the P-CSCF.

**Rejected alternatives.**

- *Sending P-CSCF addresses on every IMS session, asked for or not.* The UE asks with 000CH when it
  wants them over NAS; TS 23.501 5.16.3.4 NOTE 1 leaves other discovery options open to it.
- *Indicating voice support by default.* A voice-centric UE would then stay on 5GS with no IMS to
  register to.
