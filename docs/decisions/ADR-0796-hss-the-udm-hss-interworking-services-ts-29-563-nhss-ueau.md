## ADR-0796: HSS: the UDM-HSS interworking services (TS 29.563 Nhss_UEAU, SDM, UECM, EE, PP), increment 1

**Date:** 2026-12-14. **Status:** Proposed.

**Context.** The IMS track (ADR-0545) needs an HSS. TS 23.632 V19.2.0 4.2.2 and 4.5 put an HSS behind
the UDM for UEs whose subscription lives in EPC/IMS: the UDM finds it through the NRF (NF type HSS,
by IMSI range or HSS Group ID, `hssInfo` of TS 29.510) and calls the Nhss services of TS 29.563
V19.4.0. `docs/COMPONENT_STATUS.md` row 77 had the HSS in pipeline. The user approved this
increment's scope and every recommended choice ("all recommended, go ahead").

**Decision.** A new NF, `nfs/hss` (its own binary, `add_subdirectory(nfs/hss)`), whose API is
generated from `specs/3gpp/TS29563_Nhss_{UEAU,SDM,UECM,EE,PP}.yaml` (REL-19, added to
`SBI_CODEGEN_PILOT_FILES`/`_PATHS`). Procedures (TS 29.563 clause 5, each route behind OAuth2 with
`nf_type` HSS and the YAML's scope):

| Service | Operation | Clause | Behaviour |
|---|---|---|---|
| Nhss_UEAU | GenerateAV `POST /generate-av` | 5.2.2.2 | 5G HE AKA (`av5GHeAka`) or EAP-AKA' (`avEapAkaPrime`) from the subscriber's K/OPc/AMF/SQN with libs/aka-crypto Milenage (TS 35.206) and the TS 33.501 Annex A KDFs; SQN advanced per vector; `resynchronizationInfo` verified with f1*/f5* (AUTS), SQN set to SQN_MS + 2^16 (ADR-0037 rule), else 403 AUTHENTICATION_REJECTED; 404 USER_NOT_FOUND |
| Nhss_SDM | Get `GET /{ueId}/ue-context-in-pgw-data` | 5.3.2.2 | 200, or 404 USER_NOT_FOUND / DATA_NOT_FOUND |
| Nhss_SDM | Subscribe / Unsubscribe / Modify | 5.3.2.3-5.3.2.5 | 201 with an absolute Location; `immediateReport` answered with the current data; only `.../ue-context-in-pgw-data` can be monitored (else 501); Modify is RFC 6902 (415 otherwise), 404 CONTEXT_NOT_FOUND; Unsubscribe 404 SUBSCRIPTION_NOT_FOUND |
| Nhss_UECM | DeregisterSN `POST /deregister-sn` | 5.4.2.2 | the 5.4.2.2.2 table: single registration / EPS-to-5GS mobility deletes the MME, SGSN and MSC/VLR registrations; dual registration / without N26 the SGSN only; 204 |
| Nhss_UECM | IMEIUpdate `POST /imei-update` | 5.4.2.3 | 200 with the previous IMEI/IMEISV, 204 when none was stored |
| Nhss_UECM | RoamingStatusUpdate `POST /roaming-status-update` | 5.4.2.4 | stores the PLMN, 204 |
| Nhss_EE | Create / Update / Delete subscription | 5.5.2.2-5.5.2.4 | see the disclosure below: every monitoring configuration is 501 UNSUPPORTED_MONITORING_EVENT_TYPE with `failedMonitoringConfigs`; a subscription without configurations is stored (201 + Location); adding configurations by PATCH is 403 MODIFICATION_NOT_ALLOWED |
| Nhss_PP | Create and Update (PUT), Delete, Get `/{ueId}/pp-data-store/{afInstanceId}` | 5.6.2.2-5.6.2.5 | 201/204; an IMSI must be known (404 USER_NOT_FOUND); `mtcProviderInformation` must be on the subscriber's allowed list (403 MTC_PROVIDER_NOT_ALLOWED) |

NRF: NFRegister/heartbeat with the ADR-0757 stop-aware `std::jthread`; the profile carries the five
`nfServices` and `hssInfo{groupId, imsiRanges}` from `config/hss.json`. Store sizes are bounded
(`store_max_entries`, `store_max_entries_per_consumer`, ADR quota pattern). Telemetry: the five
`hss_*_total` counters on the metrics port. Docker image, compose entry (with the
`../../config:/build/config:ro` mount, ADR-0453), Helm chart (`replicas: 1`), generated lab/Helm
configs and GUI schema; `hss` added to the PKI lists (compose `pki-init`, CI).

**Disclosed stubs and simplifications.**

- No S6a/Diameter, no Cx/Sh: only the Nhss services towards the UDM.
- Subscriber data (K, OP/OPc, AMF, SQN, PGW data, serving-node registrations, IMEI, allowed MTC
  providers) is **seeded from `config/hss.json`** into an in-memory store. It is not persisted (the
  SQN restarts from config on each start, as the UDR's did before ADR-0037 persistence), there is no
  Ud towards an EPS UDR, and only one replica is correct. Lab K/OP values are the TS 35.207 Test Set
  1 values and are visible in the config and the GUI schema; the schema deriver marks top-level
  keys only, so the nested `subscribers[].k`/`op` are not marked credential.
- DeregisterSN deletes the stored registrations; no Cancel Location is sent to an MME/SGSN/VLR
  (none is connected).
- Nhss_EE: every event of TS 29.563 6.4 is MME-detected and no MME is connected, so every
  configuration is refused with 501 per 5.5.2.2.2 step 2e; no Notify is ever sent.
- Nhss_SDM: nothing changes the PGW data at run time, so the subscription Notification is never sent.
- Adding the five YAMLs to the codegen renames 21 existing generated names that collide
  (17 structs, 4 aliases, ADR-0017 disambiguation); the uses in nfs/nef, nfs/udm and nfs/udr were
  renamed (`EeSubscription_Nudm_EE`, `CreatedEeSubscription_Nudm_EE`,
  `MonitoringConfiguration_Nudm_EE`, `PpDataEntry_Nudm_PP`).
- SDM Subscribe for a resource other than this UE's ue-context-in-pgw-data is answered 501 with
  no `cause`: TS 29.500 Table 5.2.7.2-1 has no cause for 501 (as the UDM's and NEF's 501s).
- Found while checking this increment, not changed by it: libs/aka-crypto's
  `verify_and_decode_auts` compares MAC-S with `std::array::operator!=`, not in constant time
  (Never-repeat item 6). The UDM's resynchronisation uses the same function; a follow-up fixes it
  in the library for both.
- The UDM does not call the HSS yet (no UDM-side interworking); TS 29.562 (Nhss_ims*) is still in
  pipeline.

**Rejected alternatives.**

- Valkey-backed store with the KEK-encrypted secrets of the UDR: needs ACL users, KEK and secret
  wiring for a lab HSS that no NF calls yet; deferred to a later increment.
- Postgres store: the same wiring cost, and no other EPC data source exists to sync with.
- Answering EE monitoring with a fabricated report: would invent MME-side behaviour; 501 is what
  the clause prescribes when the HSS cannot monitor.

**Update 2026-12-19: brought up to date with `main`.** The HSS moves to port 7828 (metrics 9500),
because CAPIF (ADR-0794) took 7826, 7827 and 9499 meanwhile. The constant-time AUTS comparison
disclosed above was fixed in the library by ADR-0801. The IMS services of TS 29.562 are the next
increment (ADR-0545).
