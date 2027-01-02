# Map of functions, capabilities, tables and tests

Made by `tools/capabilities/capability_map.py` from the code; do not edit. What is missing is in
`tools/capabilities/planned.json`; a line leaves it when the capability is built and tested.

| | |
|---|---|
| Functions and business domains | 78 |
| Capabilities with a setting or a business table | 1008 |
| Business tables, each with its own screen | 7 |
| of them named in no test | 550 |
| Stores that survive a restart | 340 |
| Functions that keep nothing over a restart | 22: adm, akma-af, dcsf, easdf, gba-bsf, hello-nf, hss, icscf, imsas, imsgwf, ipsmgw, mf, n3iwf, nssaaf, nswof, oam-pm, pcscf, scscf, sepp, smsrouter, tngf, tsctsf |
| Capabilities known to be missing | 12 |

**Tests** are the test files that name both the function and the setting. This does not prove that the
effect is checked; "none" proves a gap. Settings that nearly all functions have (addresses, ports,
Valkey, limits) are left out here; the live settings test covers them in the functions it starts.

## AKMA Anchor Function (`aanf`)

Specifications: TS 33.535, TS 29.535. Tests that use it: 11.

Interfaces named in its code (its own and those it calls): `naanf-akma/v1`, `nnrf-nfm/v1`, `nudm-ee/v1`, `nudm-sdm/v2`.

What it keeps while it runs: Valkey, under its own keys.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Seconds for which the key of an application is valid | `kaf_lifetime_seconds` | `setting.kaf_lifetime_seconds` | **none** |
| An application without a token may get the SIM identity | `supi_to_af_without_token` | `setting.supi_to_af_without_token` | **none** |
| Applications that may ask for keys; empty: all that are authorised | `allowed_af_fqdns` | `allowed_af_fqdns` | **none** |
| Address of the UDM | `udm_base_url` | `setting.udm_base_url` | test_nef_charging.cpp, test_uae.cpp and 1 more |
| Applications that get the phone number in place of the SIM identity | `gpsi_af_fqdns` | `gpsi_af_fqdns` | test_akma_e2e.cpp, test_uae.cpp and 1 more |
| Refuse keys for applications to phones that roam | `deny_roaming_ues` | `setting.deny_roaming_ues` | test_akma_e2e.cpp |
| When the UDM cannot say whether a phone roams: "deny" refuses the key, "provide" gives it | `roaming_check_on_udm_failure` | `setting.roaming_check_on_udm_failure` | **none** |

## Application Data Analytics Enablement Server (`adaes`)

Specifications: TS 23.436, TS 29.549. Tests that use it: 3.

Interfaces named in its code (its own and those it calls): `adaes-callback/v1`, `logs/v1`, `ss-adae-el/v1`, `ss-adae-lruga/v1`, `ss-adae-pa/v1`, `ss-adae-sa/v1`, `ss-adae-sup/v1`, `ss-adccf-dc/v1`.

What it keeps while it runs: Valkey `core-data`, Valkey `edge-data`, Valkey `subscriptions`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Most subscriptions | `max_subscriptions` | `setting.max_subscriptions` | **none** |
| Seconds between two reports of an edge site | `collection_period_seconds` | `setting.collection_period_seconds` | test_adaes.cpp, test_adaes_capif.cpp |
| Seconds that the statistics are of; not less than one report | `statistics_window_seconds` | `setting.statistics_window_seconds` | test_adaes.cpp |
| Edge sites whose load is collected | `edge_sites` | `edge_sites`, `dnais` | test_adaes.cpp |
| Address of the NEF, for the load of slices and the data rates of phones (empty: neither) | `nef_base_url` | `setting.nef_base_url` | test_adaes.cpp, test_adaes_capif.cpp and 1 more |
| Name of this server as an application function at the NEF | `nef_af_id` | `setting.nef_af_id` | **none** |
| Services whose data rates can be asked for | `val_services` | `val_services` | test_adaes.cpp, node-config-cluster.py |
| Days that the load of a slice is kept for its usage pattern | `usage_history_days` | `setting.usage_history_days` | **none** |
| NF instance IDs that may use this server; empty: every one with a token | `consumers` | `consumers` | node-config-cluster.py |
| NF instance IDs that may ask which phones travel together; empty: nobody | `group_consumers` | `group_consumers` | test_adaes.cpp |
| Offer the northbound APIs through CAPIF | `capif` | `capif`, `apis`, `resource_owner_apis` and 2 more | test_adaes_capif.cpp |

## AIoT Data Management (`adm`)

Specifications: TS 23.369, TS 29.369. Tests that use it: 2.

Interfaces named in its code (its own and those it calls): `nadm-dm/v1`, `nadm-sec/v1`, `nudr-dr/v2`.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| UDR that keeps the profiles of the devices | `udr_base_url` | `setting.udr_base_url` | **none** |
| File of the device keys, in the certificate folder of the ADM | `device_keys_file` | `setting.device_keys_file` | test_adm.cpp, test_aiotf.cpp |
| Most authentication vectors in one answer | `max_authentication_vectors` | `setting.max_authentication_vectors` | test_adm.cpp |

## Analytics Data Repository Function (`adrf`)

Specifications: TS 23.288, TS 29.575. Tests that use it: 9.

Interfaces named in its code (its own and those it calls): `adrf-inbound/v1`, `adrf-mlmodel-files/v1`, `nadrf-datamanagement/v1`, `nadrf-mlmodelmanagement/v1`, `ndccf-datamanagement/v1`, `nnrf-nfm/v1`, `nnwdaf-datamanagement/v1`, `nnwdaf-eventssubscription/v1`.

What it keeps while it runs: PostgreSQL `data_store_records`, PostgreSQL `ml_models`, PostgreSQL `ml_store_records`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Seconds between two signs of life to the NRF | `nrf_heartbeat_seconds` | `setting.nrf_heartbeat_seconds` | **none** |
| Address of the DCCF, which collects data once for all | `dccf_base_url` | `setting.dccf_base_url` | **none** |
| Address of the NWDAF | `nwdaf_base_url` | `setting.nwdaf_base_url` | test_nwdaf_usage_pipeline.cpp |
| Data store: the server that keeps the collected data | `data_store` | `data_store` | **none** |
| Address of the database with the models | `ml_model_store_database_url` | `setting.ml_model_store_database_url` | test_adrf.cpp |
| How long stored data is kept: normally, and at most | `storage_policy` | `storage_policy` | **none** |
| Fetching of stored data: how long an answer waits | `retrieval` | `setting.retrieval` | **none** |
| Who may fetch a model: "enforced" checks each request, "not-enforced" lets all in | `ml_model_access_policy` | `setting.ml_model_access_policy` | **none** |
| Largest model that is stored, in bytes | `ml_model_download_max_bytes` | `setting.ml_model_download_max_bytes` | **none** |

## Ambient IoT Function (`aiotf`)

Specifications: TS 23.369, TS 29.569. Tests that use it: 8.

Interfaces named in its code (its own and those it calls): `aiotf-callback/v1`, `nadm-dm/v1`, `nadm-sec/v1`, `naiotf-aiot/v1`, `namf-aiot/v1`.

What it keeps while it runs: Valkey `operations`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| ADM: device data and keys (AIOT6) | `adm_base_url` | `setting.adm_base_url` | **none** |
| Ask the ADM what each application may do | `af_authorization` | `setting.af_authorization` | **none** |
| Cipher the commands to the devices | `cipher_commands` | `setting.cipher_commands` | **none** |
| Shortest reporting interval that an application may ask for (seconds) | `min_time_interval_seconds` | `setting.min_time_interval_seconds` | **none** |
| Longest inventory at one gNB (seconds) | `session_timeout_seconds` | `setting.session_timeout_seconds` | test_aiotf.cpp |
| Most operations at a time | `max_operations` | `setting.max_operations` | test_nef_ambient_iot.cpp |
| Most named devices in one request | `max_named_devices` | `setting.max_named_devices` | **none** |
| Threads that work on operations | `workers` | `setting.workers` | **none** |
| gNBs with Ambient IoT readers | `ng_ran_nodes` | `ng_ran_nodes`, `ran_node_id`, `areas` and 2 more | test_aiotf.cpp |

## AKMA Application Function (`akma-af`)

Specifications: TS 33.535, TS 29.535. Tests that use it: 4.

Interfaces named in its code (its own and those it calls): `gba-push/v1`, `nnrf-nfm/v1`.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| AAnF that gives the application keys (N62) | `aanf_base_url` | `setting.aanf_base_url` | **none** |
| GBA BSF that gives the keys of phones with GBA (N66, N67); empty: only AKMA | `gba_bsf_base_url` | `setting.gba_bsf_base_url` | **none** |
| Port where messaging systems fetch key pushes (mutual TLS) | `push_port` | `setting.push_port` | **none** |
| Who may fetch a key push for a phone: names in the certificates of the operator's messaging systems | `push_callers` | `push_callers` | test_gba.cpp |
| N67: a pushed key is asked for this long (s) | `push_key_seconds` | `setting.push_key_seconds` | **none** |
| Balance management of the BSS | `balance_management_base_url` | `setting.balance_management_base_url` | **none** |
| Name of the application, in its certificate and in the keys | `fqdn` | `setting.fqdn` | **none** |
| Realm of the sign-in before the @ | `realm_prefix` | `setting.realm_prefix` | **none** |
| Keep a phone's key for this long (s) | `context_seconds` | `setting.context_seconds` | **none** |
| A sign-in challenge is good for this long (s) | `nonce_seconds` | `setting.nonce_seconds` | **none** |
| Wait for the AAnF and the BSS (ms) | `timeout_ms` | `setting.timeout_ms` | **none** |

## Access and Mobility Management Function (`amf`)

Specifications: TS 23.501, TS 29.518. Tests that use it: 196.

Interfaces named in its code (its own and those it calls): `n5g-eir-eic/v1`, `namf-aiot/v1`, `namf-callback/v1`, `namf-comm/v1`, `namf-evts/v1`, `namf-loc/v1`, `namf-mbs-bc/v1`, `namf-mbs-comm/v1`, `namf-mt/v1`, `nausf-auth/v1`, `nlmf-loc/v1`, `nnrf-disc/v1`, `nnrf-nfm/v1`, `nnsacf-nsac/v1`, `nnssaaf-nssaa/v1`, `nnssf-nssaiavailability/v1`, `nnssf-nsselection/v2`, `npcf-am-policy-control/v1`, `npcf-ue-policy-control/v1`, `nsmf-pdusession/v1`, `nsmsf-sms/v2`, `nucmf-uecm/v1`, `nudm-sdm/v2`, `nudm-uecm/v1`, `nudsf-dr/v1`.

What it keeps while it runs: Valkey `broadcast-contexts`, Valkey `event-set-subscriptions`, Valkey `event-subscriptions`, Valkey `session-releases`, Valkey `status-subscriptions`, Valkey `ue-contexts`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address of the AUSF | `ausf_base_url` | `setting.ausf_base_url` | **none** |
| Address of the PCF | `pcf_base_url` | `setting.pcf_base_url` | test_i_smf.cpp, test_nrf_other_networks.cpp |
| Address of the SMF | `smf_base_url` | `setting.smf_base_url` | test_amf_deregistration.cpp |
| How the SMF of a session is chosen: the configured one, or by slice and DNN | `smf_selection` | `setting.smf_selection` | test_amf_ngap_handover.cpp |
| Address of the NSSF, which chooses slices | `nssf_base_url` | `setting.nssf_base_url` | **none** |
| AMF name, different for each AMF: base stations tell their AMFs apart by it (N2) | `amf_name` | `setting.amf_name` | test_amf_reallocation.cpp |
| Slices and the NSSF (N22) | `nssf_slices` | `setting.nssf_slices` | test_amf_reallocation.cpp, test_amf_slice_availability.cpp and 1 more |
| Address of the UDM | `udm_base_url` | `setting.udm_base_url` | test_amf_deregistration.cpp, test_amf_ngap_handover.cpp and 4 more |
| Slices a phone may use: those of its subscription, or all that are served | `slice_admission` | `setting.slice_admission` | **none** |
| N1: data network for a session request that names none; empty: such a request is refused | `default_dnn` | `setting.default_dnn` | **none** |
| Keep registered UEs and their sessions over a restart of the AMF | `keep_ue_contexts` | `setting.keep_ue_contexts` | spawn_guard.hpp, test_amf_deregistration.cpp |
| Slices this AMF serves (told to every gNB) | `supported_slices` | `supported_slices` | test_amf_ngap_handover.cpp, test_amf_reallocation.cpp and 4 more |
| Address of the NSACF, which limits the phones and sessions of a slice | `nsacf_base_url` | `setting.nsacf_base_url` | test_amf_deregistration.cpp, test_nsacf_hierarchy.cpp |
| Address of the SMSF | `smsf_base_url` | `setting.smsf_base_url` | test_amf_deregistration.cpp, test_service_traffic.cpp |
| NSSAAF that authenticates phones for a slice (N58) | `nssaaf_base_url` | `setting.nssaaf_base_url` | **none** |
| Authenticate a phone for the slices whose owner asks for it (N58) | `slice_authentication` | `slice_authentication` | test_slice_authentication.cpp |
| NEF that asks the USS of a drone (N51) | `nef_base_url` | `setting.nef_base_url` | test_adaes_capif.cpp, node-config-cluster.py |
| Authenticate drones at registration (N51) | `uas` | `uas`, `services` | test_drone_authentication.cpp, test_uas_core.cpp |
| Most Ambient IoT sessions at a time | `aiot_max_sessions` | `setting.aiot_max_sessions` | **none** |
| Longest wait for the first base station of a broadcast (ms) | `broadcast_first_answer_ms` | `setting.broadcast_first_answer_ms` | **none** |
| Most broadcast sessions at a time | `broadcast_max_sessions` | `setting.broadcast_max_sessions` | **none** |
| UCMF that gives out the IDs of radio capabilities (N55) | `ucmf_base_url` | `setting.ucmf_base_url` | test_radio_capability.cpp |
| Short IDs in place of the radio capabilities of phones (RACS, N55) | `radio_capability_ids` | `setting.radio_capability_ids` | test_radio_capability.cpp |
| Address of the 5G-EIR, which knows stolen devices | `eir_base_url` | `setting.eir_base_url` | **none** |
| Ask the 5G-EIR about each phone when it registers (N17) | `equipment_check` | `setting.equipment_check` | test_amf_equipment_check.cpp |
| Register at the UDM as the AMF of each phone (N8) | `udm_registration` | `setting.udm_registration` | test_amf_deregistration.cpp |
| Deregister phones that have fallen silent | `reachability` | `reachability` | test_amf_deregistration.cpp, test_amf_namf_aiot_mbs_mt.cpp and 3 more |
| Copies of the phones' contexts at the UDSF (N18) | `context_backup` | `context_backup` | test_amf_ngap_handover.cpp |
| Take a phone over from another AMF (N14) | `context_transfer` | `setting.context_transfer` | **none** |
| Charge registrations at the CHF (N41, N42) | `registration_charging` | `registration_charging`, `home_chf_base_urls`, `charge` | test_amf_deregistration.cpp |
| Address at which base stations connect (N2) | `ngap_bind_address` | `setting.ngap_bind_address` | test_amf_ngap_handover.cpp, test_amf_reallocation.cpp and 1 more |
| Port at which base stations connect (N2) | `ngap_bind_port` | `setting.ngap_bind_port` | **none** |
| Messages of different UEs handled at the same time | `ngap_workers` | `setting.ngap_workers` | **none** |
| A phone changes its base station | `handover` | `setting.handover` | test_amf_ngap_handover.cpp |
| AMF region, the first part of the AMF's identity (0 to 255) | `amf_region_id` | `setting.amf_region_id` | **none** |
| AMF set, the second part of the AMF's identity (0 to 1023) | `amf_set_id` | `setting.amf_set_id` | test_amf_ngap_handover.cpp, test_amf_reallocation.cpp |
| AMF pointer, the last part of the AMF's identity (0 to 63) | `amf_pointer` | `setting.amf_pointer` | test_amf_ngap_handover.cpp |
| Tell phones at registration that calls over 5G are offered | `ims_voice_over_ps_3gpp` | `setting.ims_voice_over_ps_3gpp` | **none** |
| Interception point: switched on or off, and how the administration function reaches it | `li_poi` | `li_poi` | test_li_amf_e2e.cpp, test_li_smsf_e2e.cpp and 6 more |
| Protection of signalling: the algorithms towards the phone, the preferred one first | `nas_security` | `nas_security`, `ciphering_priority`, `integrity_priority` and 1 more | **none** |
| Phones that go to 4G or come from there (N26) | `n26` | `n26`, `mmes`, `n26_ciphering_priority` and 1 more | test_n26.cpp |
| Who may change the slices while this function runs (TS 28.541) | `management` | `management`, `manager_certificate_names` | **none** |
| **MISSING:** Own network codes (MCC, MNC), more than one (TS 23.501 5.18, TS 28.541 pLMNInfoList) | to be made | settings: served networks | to be made: change the code; a phone of that network registers |
| **MISSING:** Total speed of a subscriber at the radio (TS 23.501 5.7.2.6, subscribedUeAmbr of TS 29.503) | to be made | UDR am_data (exists) | to be made: the gNB gets the subscriber's value |
| **MISSING:** Areas where a subscriber may not use services (TS 23.501 5.3.4.1, serviceAreaRestriction of TS 29.503) | to be made | UDR am_data (exists) | to be made: a phone outside its area is refused a session |
| **MISSING:** Radio types a subscriber may not use (TS 23.501 5.3.4.1, ratRestrictions of TS 29.503) | to be made | UDR am_data (exists) | to be made: registration over a barred radio type is refused |

## Authentication Server Function (`ausf`)

Specifications: TS 33.501, TS 29.509. Tests that use it: 40.

Interfaces named in its code (its own and those it calls): `naanf-akma/v1`, `nausf-auth/v1`, `nausf-sorprotection/v1`, `nausf-upuprotection/v1`, `nnrf-nfm/v1`, `nnssaaf-aiw/v1`, `nudm-ueau/v1`.

What it keeps while it runs: Valkey, under its own keys.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address of the UDM | `udm_base_url` | `setting.udm_base_url` | test_amf_deregistration.cpp, test_amf_ngap_handover.cpp |
| NSSAAF for phones with the login of another company (N83; empty: none) | `nssaaf_base_url` | `setting.nssaaf_base_url` | **none** |
| Keys for applications (AKMA): the AAnF that gets them, and the home network in their name; without it no such keys are made | `akma` | `setting.akma` | **none** |

## Prepay Balance Management (`balance-management`)

Specifications: TMF654. Tests that use it: 33.

Interfaces named in its code (its own and those it calls): `internal-balance/v1`.

What it keeps while it runs: PostgreSQL `balance_mgmt.adjust_balance`, PostgreSQL `balance_mgmt.audit_record`, PostgreSQL `balance_mgmt.bucket`, PostgreSQL `balance_mgmt.bucket_logical_resource`, PostgreSQL `balance_mgmt.bucket_product`, PostgreSQL `balance_mgmt.bucket_related_party`, PostgreSQL `balance_mgmt.idempotent_request`, PostgreSQL `balance_mgmt.order_operation`, PostgreSQL `balance_mgmt.purse`, PostgreSQL `balance_mgmt.reserve_balance`, PostgreSQL `balance_mgmt.spending_limit`, PostgreSQL `balance_mgmt.topup_balance`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address of the function's database, with login | `database_url` | `setting.database_url` | test_balance_management_worker_pool.cpp, test_customer_orders.cpp and 2 more |
| How often purses are looked for whose time is over, to give back what is left | `purse_end_check_seconds` | `setting.purse_end_check_seconds` | **none** |

## Binding Support Function (`bsf`)

Specifications: TS 23.501, TS 29.521. Tests that use it: 23.

Interfaces named in its code (its own and those it calls): `nbsf-management/v1`, `nnrf-nfm/v1`.

What it keeps while it runs: Valkey `pcf-bindings`, Valkey `pcf-mbs-bindings`, Valkey `pcf-ue-bindings`, Valkey `subscriptions`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|

## Common API Framework (`capif`)

Specifications: TS 23.222, TS 29.222. Tests that use it: 11.

Interfaces named in its code (its own and those it calls): `access-control-policy/v1`, `aef-security/v1`, `api-invocation-logs/v1`, `api-invoker-management/v1`, `api-provider-management/v1`, `capif-events/v1`, `capif-operations/v1`, `capif-resource-owner/v1`, `capif-routing-info/v1`, `capif-security/v1`, `logs/v1`, `open-api-disc/v1`, `published-apis/v1`, `service-apis/v1`.

What it keeps while it runs: Valkey, under its own keys.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Port at which a new partner application onboards | `onboarding_port` | `setting.onboarding_port` | test_capif_owner_and_peers.cpp |
| Address that applications are told for the CAPIF services | `api_root` | `setting.api_root` | test_capif_owner_and_peers.cpp |
| Address at which a new partner application onboards | `onboarding_api_root` | `setting.onboarding_api_root` | test_capif_owner_and_peers.cpp |
| Name of this CAPIF core function | `ccf_id` | `setting.ccf_id` | test_capif_access.cpp, test_capif_owner_and_peers.cpp |
| File with the authorities that are accepted | `trust_bundle_path` | `setting.trust_bundle_path` | **none** |
| File with the certificate of the authority that signs the certificates of partners | `ccf_ca_cert_path` | `setting.ccf_ca_cert_path` | **none** |
| File with the key of that authority | `ccf_ca_key_path` | `setting.ccf_ca_key_path` | **none** |
| File with the key that encrypts the secrets of partner applications | `regsec_kek_file` | `setting.regsec_kek_file` | **none** |
| Issuers of onboarding credentials: whose signed credential lets a partner onboard | `credential_issuers` | `credential_issuers` | **none** |
| Hours for which the certificate of a partner application is valid | `issued_cert_validity_hours` | `setting.issued_cert_validity_hours` | **none** |
| File with the key that signs the tokens of partner applications | `token_private_key_path` | `setting.token_private_key_path` | **none** |
| Seconds for which a token of a partner application is valid | `token_validity_seconds` | `setting.token_validity_seconds` | **none** |
| How partner applications may sign in: with a certificate (PKI) or a token (OAUTH) | `supported_security_methods` | `supported_security_methods` | **none** |
| Most providers of APIs | `max_provider_domains` | `setting.max_provider_domains` | **none** |
| Most partner applications | `max_api_invokers` | `setting.max_api_invokers` | **none** |
| Most published APIs | `max_service_apis` | `setting.max_service_apis` | **none** |
| Most subscriptions to events | `max_event_subscriptions` | `setting.max_event_subscriptions` | **none** |
| Most recorded calls of APIs | `max_invocation_logs` | `setting.max_invocation_logs` | **none** |
| Functions that may ask for the consent of a customer (name in the certificate) | `resource_owner_functions` | `resource_owner_functions` | test_capif_owner_and_peers.cpp |
| Certificates that count as operators here | `operators` | `operators` | **none** |
| Providers that may read the calls of other providers, such as the analytics server | `log_readers` | `log_readers`, `reads` | test_adaes_capif.cpp |
| Other CAPIF core functions (CAPIF-6) | `peers` | `peers` | test_capif_owner_and_peers.cpp |
| Calls of partner applications: how many calls, and how many in a second, each application may make to each API | `access_control_policies` | `access_control_policies` | **none** |

## Cell Broadcast Centre Function (`cbcf`)

Specifications: TS 23.041, TS 29.518. Tests that use it: 3.

Interfaces named in its code (its own and those it calls): `cbcf-callback/v1`, `cbcf/v1`, `namf-comm/v1`, `nnrf-disc/v1`, `nnrf-nfm/v1`.

What it keeps while it runs: Valkey `warnings`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Who may send public warnings: names in the certificates of the authorities' systems (cell broadcast entities) | `cbe_names` | `cbe_names` | **none** |
| N50: time between two searches for AMFs, and renewals of the subscriptions at them (s) | `amf_refresh_seconds` | `setting.amf_refresh_seconds` | test_public_warning.cpp |
| N50: time until an AMF that did not take a warning is tried again (s) | `amf_retry_seconds` | `setting.amf_retry_seconds` | test_public_warning.cpp |
| Most warnings, with those that ended in the last 24 hours | `max_warnings` | `setting.max_warnings` | **none** |

## Charging Function (`chf`)

Specifications: TS 32.290, TS 32.291. Tests that use it: 106.

Interfaces named in its code (its own and those it calls): `chf-admin/v1`, `internal-balance/v1`, `internal-billing/v1`, `nchf-convergedcharging/v3`, `nchf-offlineonlycharging/v1`, `nchf-spendinglimitcontrol/v1`, `nnrf-nfm/v1`, `smsc-admin/v1`.

What it keeps while it runs: PostgreSQL `cdr`, PostgreSQL `chf_rating.applied_customer_billing_rate`, PostgreSQL `chf_rating.audit_record`, PostgreSQL `chf_rating.rating_decision`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| This network's PLMNs | `home_plmns` | `home_plmns` | test_nrf_other_networks.cpp, test_visited_charging.cpp and 1 more |
| N47: networks whose SMFs may charge this network's subscribers here | `visited_networks` | `visited_networks` | test_nrf_other_networks.cpp, test_visited_charging.cpp |
| N47: names in the certificate of this network's SEPP. Only its word is taken for the network that a request comes from | `sepp_certificate_names` | `sepp_certificate_names` | test_nrf_other_networks.cpp |
| Address of the product catalog | `product_catalog_base_url` | `setting.product_catalog_base_url` | test_chf_failover.cpp, test_nrf_other_networks.cpp |
| Address of the balance management | `balance_management_base_url` | `setting.balance_management_base_url` | test_chf_failover.cpp, test_nrf_other_networks.cpp |
| Address of the subscriber management | `subscriber_management_base_url` | `setting.subscriber_management_base_url` | **none** |
| Products of customers: charge each customer by the products that they have, and what applies to those who have none | `customer_products` | `customer_products`, `default_offering_ids` | test_chf_default_products.cpp, test_chf_ro_charging.cpp and 1 more |
| Address of the database with products, ratings and bills | `rating_database_url` | `setting.rating_database_url` | test_node_config.cpp, test_settings_tables.cpp and 1 more |
| Seconds for which a request that is sent twice is recognised and charged once; 0: never | `idempotency_key_ttl_seconds` | `setting.idempotency_key_ttl_seconds` | **none** |
| Seconds until a settlement that the balance did not take is tried again | `settlement_retry_seconds` | `setting.settlement_retry_seconds` | test_chf_failover.cpp, test_chf_ro_charging.cpp and 1 more |
| Seconds after which an SMS without a result gives back the money that it holds | `sms_session_timeout_seconds` | `setting.sms_session_timeout_seconds` | test_sms_charging.cpp |
| Seconds for which a grant over Diameter is valid; a session that is silent for twice as long is closed | `credit_session_validity_seconds` | `setting.credit_session_validity_seconds` | test_chf_ro_charging.cpp |
| Milliseconds between two looks for that answer | `idempotency_wait_poll_ms` | `setting.idempotency_wait_poll_ms` | **none** |
| A repeated request waits at most this long for the answer to the first, in milliseconds | `idempotency_wait_max_ms` | `setting.idempotency_wait_max_ms` | **none** |
| After this many seconds another CHF takes over a request whose CHF has stopped | `idempotency_claim_seconds` | `setting.idempotency_claim_seconds` | test_chf_failover.cpp, test_chf_ro_charging.cpp |
| Address of Doris | `doris_host` | `setting.doris_host` | test_node_config.cpp, test_cdr_billing_chain.cpp and 2 more |
| Port of Doris | `doris_port` | `setting.doris_port` | test_node_config.cpp, test_cdr_billing_chain.cpp and 2 more |
| Addresses at which Doris takes records in bulk | `doris_load_urls` | `doris_load_urls` | test_cdr_doris_outage.cpp |
| Login for Doris | `doris_user` | `setting.doris_user` | test_node_config.cpp, test_cdr_billing_chain.cpp and 2 more |
| Password for Doris | `doris_password` | `setting.doris_password` | test_node_config.cpp, test_settings_tables.cpp and 3 more |
| Name of the Doris database with the charging records | `doris_database` | `setting.doris_database` | test_node_config.cpp, test_cdr_billing_chain.cpp and 2 more |
| Addresses of the event bus for charging records; empty: none | `cdr_event_bus_brokers` | `setting.cdr_event_bus_brokers` | test_cdr_event_bus.cpp, test_chf_shutdown.cpp and 2 more |
| Topic of the charging records on the event bus | `cdr_event_bus_topic` | `setting.cdr_event_bus_topic` | test_cdr_event_bus.cpp, test_database_load.cpp |
| The CHF itself writes the charging records into Doris; off: Doris takes them from the event bus | `cdr_direct_insert` | `setting.cdr_direct_insert` | test_chf_shutdown.cpp, test_li_chf_e2e.cpp |
| Charging records sent to Doris at a time. 0 = automatic: 500 with a journal (cdr_journal_dir), 1 without | `cdr_batch_size` | `setting.cdr_batch_size` | test_sms_charging.cpp |
| Longest time a charging record waits for its batch, in milliseconds | `cdr_flush_interval_ms` | `setting.cdr_flush_interval_ms` | **none** |
| So many charging records can wait while Doris does not answer | `cdr_outage_buffer_rows` | `setting.cdr_outage_buffer_rows` | **none** |
| Folder on disk where charging records wait until Doris has them; empty: they wait in memory only | `cdr_journal_dir` | `setting.cdr_journal_dir` | **none** |
| Milliseconds that the last records have to reach the event bus when the CHF stops | `cdr_event_bus_flush_timeout_ms` | `setting.cdr_event_bus_flush_timeout_ms` | **none** |
| A model proposes the size of grants within the two limits; the rules of the CHF still decide | `ai_quota_sizing_enabled` | `setting.ai_quota_sizing_enabled` | **none** |
| The model may make a grant no smaller than this part of the normal size | `ai_quota_multiplier_min` | `setting.ai_quota_multiplier_min` | **none** |
| The model may make a grant at most this many times the normal size | `ai_quota_multiplier_max` | `setting.ai_quota_multiplier_max` | **none** |
| File with the model for the size of grants; empty: none | `quota_model_path` | `setting.quota_model_path` | **none** |
| The model must answer within this many microseconds, or the grant is decided without it | `ai_quota_latency_budget_us` | `setting.ai_quota_latency_budget_us` | **none** |
| Port for Diameter charging (Gy and Ro) | `diameter_port` | `setting.diameter_port` | test_chf_failover.cpp, test_service_traffic.cpp |
| Diameter (Gy, Ro, Rf, Sy): sessions of one peer that are served at a time | `diameter_lanes_per_connection` | `setting.diameter_lanes_per_connection` | **none** |
| Port for prepaid calls and messages of 2G and 3G exchanges (CAP) | `cap_port` | `setting.cap_port` | test_chf_failover.cpp, test_service_traffic.cpp |
| Connections to that database that are kept open | `rating_db_pool_size` | `setting.rating_db_pool_size` | **none** |
| Seconds between two looks at the product catalog; a new price works after this time at the latest | `catalog_snapshot_refresh_interval_seconds` | `setting.catalog_snapshot_refresh_interval_seconds` | **none** |
| Whether the end of a session is settled by its final figure or by the sum of its reports. It must fit the usage reports of SMF and UPF | `usage_settlement_mode` | `setting.usage_settlement_mode` | test_n28_spending_counters.cpp |
| Largest data grant at a time, in megabytes. A smaller one lets a speed step come closer to its limit, and makes more requests | `max_volume_grant_megabytes` | `setting.max_volume_grant_megabytes` | **none** |
| Rating group of an SMS; a price for SMS names the same | `sms_rating_group` | `setting.sms_rating_group` | **none** |
| Strange use: switched on or off, and how long a use that looks strange is stopped | `strange_use` | `strange_use` | test_nwdaf_charging_facts.cpp |
| Spending counters: from which amount in which period a customer changes status | `policy_counters` | `policy_counters`, `limits` | test_n28_spending_counters.cpp, test_policy_counter.cpp and 1 more |
| Interception point: switched on or off, and how the administration function reaches it | `li_poi` | `li_poi` | test_li_chf_e2e.cpp, test_li_smsf_e2e.cpp and 4 more |

## Data Collection Coordination Function (`dccf`)

Specifications: TS 23.288, TS 29.574. Tests that use it: 13.

Interfaces named in its code (its own and those it calls): `namf-evts/v1`, `ndccf-contextmanagement/v1`, `ndccf-datamanagement/v1`, `nmfaf-3dadatamanagement/v1`, `nnrf-nfm/v1`, `nnsacf-slice-ee/v1`, `nnwdaf-eventssubscription/v1`.

What it keeps while it runs: Valkey, under its own keys.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Seconds between two signs of life to the NRF | `nrf_heartbeat_seconds` | `setting.nrf_heartbeat_seconds` | **none** |
| Address of the MFAF, which passes collected data on | `mfaf_base_url` | `setting.mfaf_base_url` | **none** |
| Address of the AMF | `amf_base_url` | `setting.amf_base_url` | **none** |
| Address of the NSACF, which limits the phones and sessions of a slice | `nsacf_base_url` | `setting.nsacf_base_url` | **none** |
| Address of the NWDAF | `nwdaf_base_url` | `setting.nwdaf_base_url` | test_nwdaf_usage_pipeline.cpp |
| Requests about one customer: "consumer-checked" refuses them unless the function that asks says that it has checked the consent, "not-enforced" takes all | `user_consent_policy` | `setting.user_consent_policy` | **none** |

## Data Channel Signalling Function (`dcsf`)

Specifications: TS 23.228, TS 29.175. Tests that use it: 4.

Interfaces named in its code (its own and those it calls): `imsas-callback/v1`, `nhss-ims-sdm/v1`, `nimsas-mc/v1`, `nnrf-disc/v1`.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| HSS that keeps the users' data (N72) | `hss_base_url` | `setting.hss_base_url` | **none** |
| Service indication of this DCSF's data at the HSS (N72) | `service_indication` | `setting.service_indication` | **none** |
| IMS domains it serves, for the NRF; empty: every one | `ims_domain_names` | `ims_domain_names` | **none** |
| Longest wait for the HSS and the IMS AS (ms) | `answer_time_ms` | `setting.answer_time_ms` | **none** |
| IPv4 address where phones get the list of their applications, through the media function (MDC1); auto: the address of this function | `application_list_address` | `setting.application_list_address` | **none** |
| TCP port of that list | `application_list_port` | `setting.application_list_port` | **none** |
| Where the applications are kept; the name of one follows after a slash. Empty: phones see the list, but cannot load an application | `application_repository_url` | `setting.application_repository_url` | test_pcscf.cpp |
| Most calls at the same time that can show the list | `max_application_lists` | `setting.max_application_lists` | **none** |

## 5G Direct Discovery Name Management Function (`ddnmf`)

Specifications: TS 23.304, TS 24.554. Tests that use it: 2.

Interfaces named in its code (its own and those it calls): `nudm-sdm/v2`.

What it keeps while it runs: Valkey `entries`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address for phones (PC3a) | `pc3a_bind_address` | `setting.pc3a_bind_address` | node-config-cluster.py |
| Port for phones (PC3a, TLS 1.3 with a key of the SIM) | `pc3a_port` | `setting.pc3a_port` | node-config-cluster.py |
| Requests of phones answered at a time | `pc3a_threads` | `setting.pc3a_threads` | **none** |
| Most connections of phones | `pc3a_max_connections` | `setting.pc3a_max_connections` | **none** |
| AAnF that has the keys of phones with AKMA | `aanf_base_url` | `setting.aanf_base_url` | **none** |
| GBA BSF that has the keys of phones with GBA | `gba_bsf_base_url` | `setting.gba_bsf_base_url` | **none** |
| Address of the UDM | `udm_base_url` | `setting.udm_base_url` | **none** |
| Longest wait for the AAnF, the BSF, the UDM and the CHF (ms) | `timeout_ms` | `setting.timeout_ms` | **none** |
| Time a key and a permission of a phone are kept (s) | `context_seconds` | `setting.context_seconds` | **none** |
| Name that phones reach this 5G DDNMF by; the certificate and the BSF need it too | `fqdn` | `setting.fqdn` | **none** |
| Network of this function | `plmn_id` | `setting.plmn_id` | **none** |
| Most announcements and filters of one phone | `max_entries_per_ue` | `setting.max_entries_per_ue` | **none** |
| Apps that may discover, and what | `applications` | `applications`, `prose_application_ids` | test_ddnmf.cpp, node-config-cluster.py |
| Time a phone may announce a code (min, T5060) | `announce_minutes` | `setting.announce_minutes` | node-config-cluster.py |
| Time a phone may look for a code (min, T5064) | `monitor_minutes` | `setting.monitor_minutes` | **none** |
| Time a phone may take a match for true (min, T5072) | `match_minutes` | `setting.match_minutes` | node-config-cluster.py |
| Time after which a phone reports a match again (min, T5074) | `match_refresh_minutes` | `setting.match_refresh_minutes` | **none** |
| Largest difference of a phone's clock (s, Max Offset) | `max_offset_seconds` | `setting.max_offset_seconds` | **none** |
| Oldest match a phone may report (s) | `match_report_max_age_seconds` | `setting.match_report_max_age_seconds` | **none** |
| Charging at the CHF (N48) | `prose_charging` | `prose_charging` | test_ddnmf.cpp |

## Edge Application Server Discovery Function (`easdf`)

Specifications: TS 23.548, TS 29.556. Tests that use it: 4.

Interfaces named in its code (its own and those it calls): `neasdf-baselinednspattern/v1`, `neasdf-dnscontext/v1`, `nnrf-nfm/v1`.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Addresses the DNS server listens at | `dns_bind_addresses` | `dns_bind_addresses` | test_easdf_e2e.cpp |
| DNS port (phones always use 53) | `dns_port` | `setting.dns_port` | test_easdf_e2e.cpp |
| DNS address that phones get; auto: the address of the SBI | `dns_address_for_phones` | `setting.dns_address_for_phones` | **none** |
| Networks of phones; others get no answer | `phone_networks` | `phone_networks` | test_easdf_e2e.cpp |
| DNS servers for names without a rule of their own, asked in this order | `dns_servers` | `dns_servers` | test_smf_edge_discovery.cpp, test_easdf_e2e.cpp |
| Longest wait for one DNS server (ms) | `dns_server_timeout_ms` | `setting.dns_server_timeout_ms` | **none** |
| Longest time an answer is held for the SMF (ms) | `smf_answer_time_ms` | `setting.smf_answer_time_ms` | test_easdf_e2e.cpp |
| Lifetime of answers the SMF makes (s) | `answer_ttl_seconds` | `setting.answer_ttl_seconds` | **none** |
| Most sessions with DNS rules | `max_contexts` | `setting.max_contexts` | **none** |
| Most answers held for one session | `max_buffered_messages` | `setting.max_buffered_messages` | **none** |

## Edge Configuration Server (`ecs`)

Specifications: TS 23.558, TS 29.558. Tests that use it: 4.

Interfaces named in its code (its own and those it calls): `ecs-callback/v1`, `eecs-ae/v1`, `eecs-ecsdiscovery/v1`, `eecs-eesregistration/v1`, `eecs-eim/v1`, `eecs-esp/v1`, `eecs-serviceprovisioning/v1`, `eecs-targeteesdiscovery/v1`, `ss-adae-el/v1`.

What it keeps while it runs: Valkey `acr-events`, Valkey `common-servers`, Valkey `partner-subscriptions`, Valkey `phones`, Valkey `servers`, Valkey `subscriptions`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| NEF that tells where a phone is; empty: it is not asked | `nef_base_url` | `setting.nef_base_url` | test_adaes.cpp, test_ecs.cpp and 1 more |
| Most edge enabler servers that are registered | `max_registrations` | `setting.max_registrations` | **none** |
| Longest time of a registration (s); 0: no limit | `registration_max_lifetime_seconds` | `setting.registration_max_lifetime_seconds` | test_ees.cpp |
| Most subscriptions of phones | `max_subscriptions` | `setting.max_subscriptions` | **none** |
| How long a phone may keep an answer (s); 0: no limit | `answer_lifetime_seconds` | `setting.answer_lifetime_seconds` | **none** |
| Data networks with edge servers, and how a phone connects to them | `edge_data_networks` | `edge_data_networks`, `dnais`, `tais` | test_adaes.cpp, test_ecs.cpp |
| Which API callers may register the edge servers of a provider; empty: not checked | `providers` | `providers` | test_ecs.cpp, test_ees.cpp |
| Edge configuration servers of other providers with an agreement | `partners` | `partners`, `shares`, `networks` and 1 more | test_ecs.cpp |
| Load of the data networks with edge servers | `edge_load` | `setting.edge_load` | test_adaes.cpp |
| Most common servers of application groups | `max_common_servers` | `setting.max_common_servers` | **none** |
| NF instance IDs that may use this server; empty: every one with a token | `consumers` | `consumers` | **none** |
| Offer the northbound APIs through CAPIF | `capif` | `capif`, `apis`, `resource_owner_apis` and 2 more | **none** |

## Edge Enabler Server (`ees`)

Specifications: TS 23.558, TS 29.558. Tests that use it: 4.

Interfaces named in its code (its own and those it calls): `ecas-selected-ees/v1`, `eecs-ae/v1`, `eecs-eesregistration/v1`, `eecs-eim/v1`, `eecs-targeteesdiscovery/v1`, `eees-acr-param/v1`, `eees-acrevents/v1`, `eees-acrmgntevent/v1`, `eees-acrstatus-update/v1`, `eees-appclientinformation/v1`, `eees-appctxtreloc/v1`, `eees-cea/v1`, `eees-easdiscovery/v1`, `eees-easinfoprov/v1`, `eees-easregistration/v1`, `eees-eeccontextreloc/v1`, `eees-eecregistration/v1`, `eees-session-with-qos/v1`, `eees-tie/v1`, `eees-ueidentifier/v1`, `eees-uelocation/v1`, `ees-callback/v1`, `ss-adccf-dc/v1`.

What it keeps while it runs: Valkey `bindings`, Valkey `client-watches`, Valkey `clients`, Valkey `groups`, Valkey `influences`, Valkey `load`, Valkey `phone-events`, Valkey `phones`, Valkey `places`, Valkey `qos`, Valkey `registrations`, Valkey `server-events`, Valkey `subscriptions`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| NEF that tells where the phones are that subscribed (empty: nobody is asked) | `nef_base_url` | `setting.nef_base_url` | test_adaes.cpp, test_ecs.cpp and 1 more |
| Most application servers that are registered | `max_registrations` | `setting.max_registrations` | **none** |
| Other edge sites that phones come from and go to | `peer_ees` | `peer_ees` | test_adaes.cpp, test_ees.cpp |
| Servers in the cloud that applications go to when no edge site has one | `cloud_servers` | `cloud_servers` | test_ees.cpp |
| Providers whose application servers may ask where a phone is (empty: nobody) | `location_providers` | `location_providers` | test_ees.cpp |
| Providers whose application servers may know which phones have an application for them (empty: nobody) | `client_info_providers` | `client_info_providers` | test_ees.cpp |
| Providers whose application servers may have phones' traffic led to them at this edge site (empty: nobody) | `influence_providers` | `influence_providers` | test_ees.cpp |
| Most phones and groups whose traffic one request of a server may lead | `max_influenced_phones` | `setting.max_influenced_phones` | test_ees.cpp |
| Longest time of a registration (s); 0: no limit | `registration_max_lifetime_seconds` | `setting.registration_max_lifetime_seconds` | test_ees.cpp |
| Most servers in one answer to a phone | `max_discovered` | `setting.max_discovered` | **none** |
| Most phones that hear of changes of the servers | `max_subscriptions` | `setting.max_subscriptions` | **none** |
| Which API callers may register the servers of a provider; empty: not checked | `providers` | `providers` | test_ecs.cpp, test_ees.cpp |
| Charge edge services at the CHF (N49); the provider of the server pays | `edge_charging` | `edge_charging` | test_ees.cpp |
| Register this EES at an Edge Configuration Server, so that phones find it | `ecs` | `ecs`, `profile`, `app_locs` | test_adaes.cpp, test_ecs.cpp and 1 more |
| When the data network of this site has too many applications | `overload` | `setting.overload` | test_adaes.cpp |
| Who may hear how many phones and applications are here (NF instance IDs); empty: everybody with a token | `load_consumers` | `load_consumers` | **none** |
| Offer the northbound APIs through CAPIF | `capif` | `capif`, `apis`, `resource_owner_apis` and 2 more | test_capif_nef.cpp |

## 5G-Equipment Identity Register (`eir`)

Specifications: TS 23.501, TS 29.511. Tests that use it: 15.

Interfaces named in its code (its own and those it calls): `n5g-eir-eic/v1`, `nnrf-nfm/v1`.

What it keeps while it runs: PostgreSQL `eir.equipment`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address of the function's database, with login | `database_url` | `setting.database_url` | test_bff_security.cpp, node-config-cluster.py |
| Phones by the beginning of their IMEI: 8 digits for a type, 14 for one phone; the longest that fits decides | `equipment_lists` | `equipment_lists`, `permitted`, `prohibited` and 1 more | test_amf_equipment_check.cpp, node-config-cluster.py |
| Devices (operators edit it) | screen **Network data, Devices** | `eir.equipment` | test_function_tables.cpp, test_bff_security.cpp, node-config-cluster.py |
| **MISSING:** Which prohibited devices tried to register, when and where (TS 29.511; what professional EIRs keep) | to be made | PostgreSQL: eir.refused_device (written by the EIR) | to be made: a prohibited phone registers; the screen shows it |

## Bootstrapping Server Function (`gba-bsf`)

Specifications: TS 33.220, TS 29.309. Tests that use it: 2.

Interfaces named in its code (its own and those it calls): `nbsp-gba/v1`, `nhss-gba-sdm/v1`, `nhss-gba-ueau/v1`, `nnrf-nfm/v1`, `nudm-ueau/v1`.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address for the phones (Ub) | `ub_bind_address` | `setting.ub_bind_address` | **none** |
| Port for the phones (Ub, HTTP) | `ub_port` | `setting.ub_port` | **none** |
| Names of this BSF, as phones make them from their IMSI (TS 23.003 clause 16.2); the realm of the challenge | `bsf_names` | `bsf_names` | **none** |
| HSS (N65); empty: no HSS, all subscribers are at the UDM | `hss_base_url` | `setting.hss_base_url` | **none** |
| UDM (N68), asked when the HSS does not have the subscriber | `udm_base_url` | `setting.udm_base_url` | **none** |
| Digits of the network code (MNC) in an IMSI of this network | `mnc_digits` | `setting.mnc_digits` | **none** |
| A key from a bootstrapping is good for this long (s) | `key_lifetime_seconds` | `setting.key_lifetime_seconds` | **none** |
| N67: most that an application may ask for a pushed key (s) | `push_key_max_seconds` | `setting.push_key_max_seconds` | **none** |
| A phone has this long to answer a challenge (s) | `challenge_seconds` | `setting.challenge_seconds` | **none** |
| Wrong answers of one phone in a row before it is refused (403) | `max_failures` | `setting.max_failures` | **none** |
| Most phones with a key at the same time | `max_keys` | `setting.max_keys` | **none** |
| Wait for the HSS and the UDM (ms) | `timeout_ms` | `setting.timeout_ms` | **none** |
| Applications (NAFs) that get keys (N66, N67) | `nafs` | `nafs`, `fqdns`, `gs_ids` and 1 more | **none** |

## Gateway Mobile Location Centre (`gmlc`)

Specifications: TS 23.273, TS 29.515. Tests that use it: 12.

Interfaces named in its code (its own and those it calls): `namf-loc/v1`, `ngmlc-loc/v1`, `nnrf-nfm/v1`, `nudm-sdm/v2`, `nudm-uecm/v1`.

What it keeps while it runs: Valkey `location-contexts`, Valkey `location-update-subscriptions`, PostgreSQL `gmlc.client`, PostgreSQL `gmlc.application_id`, PostgreSQL `gmlc.location_request`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address of the function's database, with login | `database_url` | `setting.database_url` | test_location_e2e.cpp, test_bff_security.cpp |
| A company that is not in the table Who may locate phones: refuse it, or allow it when the subscriber agrees | `unknown_clients` | `setting.unknown_clients` | **none** |
| A subscriber who has said nothing about being located: refuse it, or allow it | `without_privacy_data` | `setting.without_privacy_data` | **none** |
| Days for which location requests and positions are kept | `request_log_days` | `setting.request_log_days` | **none** |
| Who may locate phones (operators edit it) | screen **Network data, Who may locate phones** | `gmlc.client` | test_location.cpp, test_location_e2e.cpp |
| Names of phones in applications (operators edit it) | screen **Network data, Names of phones in applications** | `gmlc.application_id` | **none** |
| Location requests and positions (the function writes it) | screen **Network data, Location requests and positions** | `gmlc.location_request` | test_location.cpp, test_location_e2e.cpp |
| **MISSING:** Location requests for later, again and again, or when a phone enters an area (TS 23.273, TS 29.515) | to be made | PostgreSQL: location request, location report | to be made: request, result and report are there after a restart |

## Example Network Function (`hello-nf`)

Specifications: TS 29.510. Tests that use it: 200.

Interfaces named in its code (its own and those it calls): `nnrf-nfm/v1`.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|

## Home Subscriber Server (`hss`)

Specifications: TS 23.632, TS 29.562. Tests that use it: 26.

Interfaces named in its code (its own and those it calls): `nhss-ee/v1`, `nhss-gba-sdm/v1`, `nhss-gba-ueau/v1`, `nhss-ims-ee/v1`, `nhss-ims-sdm/v1`, `nhss-ims-ueau/v1`, `nhss-ims-uecm/v1`, `nhss-pp/v1`, `nhss-sdm/v1`, `nhss-ueau/v1`, `nhss-uecm/v1`, `nnrf-nfm/v1`.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Longest repository data of one service (octets, base64) | `repository_data_max_octets` | `setting.repository_data_max_octets` | **none** |
| Group of this HSS | `hss_group_id` | `setting.hss_group_id` | **none** |
| SIM numbers of this HSS: the ranges that it serves | `imsi_ranges` | `imsi_ranges` | **none** |
| Subscribers of this HSS: for tests; customers come from orders | `subscribers` | `subscribers`, `ue_context_in_pgw_data`, `pgw_info` and 9 more | test_bff_units.cpp |
| Private call identities of this HSS: patterns for those that it serves | `ims_private_identity_ranges` | `ims_private_identity_ranges` | **none** |
| Public call identities of this HSS: patterns of numbers and addresses that it serves | `ims_public_identity_ranges` | `ims_public_identity_ranges` | **none** |
| Call subscriptions: identities and services of each customer; for tests, customers come from orders | `ims_subscriptions` | `ims_subscriptions`, `private_identities`, `implicit_registration_sets` and 26 more | **none** |
| **MISSING:** Subscribers in a database, not in the settings (TS 29.562, TS 29.563) | to be made | PostgreSQL: HSS subscriber | to be made: a new subscriber without a change of settings; there after a restart |

## Interrogating Call Session Control Function (`icscf`)

Specifications: TS 23.228, TS 24.229. Tests that use it: 4.

Interfaces named in its code (its own and those it calls): `nhss-ims-sdm/v1`, `nhss-ims-uecm/v1`, `nnrf-nfm/v1`.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address of the HSS | `hss_base_url` | `setting.hss_base_url` | **none** |
| Address for SIP | `sip_bind_address` | `setting.sip_bind_address` | node-config-cluster.py |
| Port for SIP | `sip_port` | `setting.sip_port` | node-config-cluster.py |
| SIP addresses that mean this server | `sip_own_uris` | `sip_own_uris` | **none** |
| Networks of the own call servers; SIP from anywhere else is not accepted | `sip_trusted_networks` | `sip_trusted_networks` | node-config-cluster.py |
| Most SIP transactions at a time | `sip_max_transactions` | `setting.sip_max_transactions` | **none** |
| Milliseconds that the S-CSCF has to answer | `scscf_response_timeout_ms` | `setting.scscf_response_timeout_ms` | test_icscf.cpp |
| Servers for registered customers (S-CSCF): names, addresses and what each can do | `scscfs` | `scscfs`, `capabilities` | test_icscf.cpp, node-config-cluster.py |
| So many questions to the HSS are asked at the same time | `hss_worker_threads` | `setting.hss_worker_threads` | **none** |
| So many questions to the HSS can wait | `hss_max_pending_queries` | `setting.hss_max_pending_queries` | **none** |

## IMS Application Server (`imsas`)

Specifications: TS 23.228, TS 24.229. Tests that use it: 6.

Interfaces named in its code (its own and those it calls): `hss-callback/v1`, `nhss-ims-sdm/v1`, `nhss-ims-uecm/v1`, `nimsas-ee/v1`, `nimsas-ipp/v1`, `nimsas-ism/v1`, `nimsas-mc/v1`, `nmf-mrm/v1`, `nnrf-disc/v1`, `nnrf-nfm/v1`.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| HSS where this server registers for its users (N71) | `hss_base_url` | `setting.hss_base_url` | **none** |
| Address for SIP | `sip_bind_address` | `setting.sip_bind_address` | **none** |
| Port for SIP | `sip_port` | `setting.sip_port` | **none** |
| Where the S-CSCF reaches this server; the S-CSCF's filter criteria name it | `sip_route_uri` | `setting.sip_route_uri` | **none** |
| Networks of the own call servers; SIP from anywhere else is not accepted | `sip_trusted_networks` | `sip_trusted_networks` | **none** |
| User registrations handled at one time | `sip_worker_threads` | `setting.sip_worker_threads` | **none** |
| User registrations that may wait; more are refused | `sip_max_pending_requests` | `setting.sip_max_pending_requests` | **none** |
| SIP requests under way at one time | `sip_max_transactions` | `setting.sip_max_transactions` | **none** |
| A call needs the DCSF's consent for data channels (N72); off: calls have them unasked | `data_channel_control` | `setting.data_channel_control` | **none** |
| Show the card of a company (name, logo) on the calls of its numbers | `caller_cards` | `setting.caller_cards` | **none** |
| Let a card pass that the phone or exchange of the caller sent; else it is removed | `caller_cards_from_phones` | `setting.caller_cards_from_phones` | **none** |
| After how long a card is read again at the HSS (s) | `caller_card_refresh_seconds` | `setting.caller_card_refresh_seconds` | **none** |
| Where the DCSF takes session events; empty: from the NRF | `dcsf_notification_uri` | `setting.dcsf_notification_uri` | **none** |
| Longest wait for the DCSF (ms); then the call goes on without data channels | `dcsf_answer_time_ms` | `setting.dcsf_answer_time_ms` | **none** |
| Media function for data channels that end in the network; empty: the NRF names it | `mf_base_url` | `setting.mf_base_url` | **none** |
| Most calls at the same time in which a company has an application | `max_network_sessions` | `setting.max_network_sessions` | **none** |
| Calls watched at one time; more go on unwatched | `max_calls` | `setting.max_calls` | **none** |

## IMS Gateway Function (`imsgwf`)

Specifications: TS 32.260, TS 32.299. Tests that use it: 5.

Interfaces named in its code (its own and those it calls): `nchf-convergedcharging/v3`, `nhss-ims-sdm/v1`, `nnrf-nfm/v1`.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address of the HSS | `hss_base_url` | `setting.hss_base_url` | **none** |
| Seconds for which the SIM identity of a caller is remembered | `identity_cache_seconds` | `setting.identity_cache_seconds` | **none** |
| Address for SIP | `sip_bind_address` | `setting.sip_bind_address` | node-config-cluster.py |
| Port for SIP | `sip_port` | `setting.sip_port` | node-config-cluster.py |
| SIP address at which this server gets calls | `sip_route_uri` | `setting.sip_route_uri` | **none** |
| Networks of the own call servers; SIP from anywhere else is not accepted | `sip_trusted_networks` | `sip_trusted_networks` | node-config-cluster.py |
| So many SIP requests are worked on at the same time | `sip_worker_threads` | `setting.sip_worker_threads` | **none** |
| So many SIP requests can wait | `sip_max_pending_requests` | `setting.sip_max_pending_requests` | **none** |
| Most SIP transactions at a time | `sip_max_transactions` | `setting.sip_max_transactions` | **none** |
| Most calls at a time | `max_calls` | `setting.max_calls` | **none** |
| How calls are charged: "ro" is Diameter, "nchf" the service of the CHF | `charging_interface` | `setting.charging_interface` | node-config-cluster.py |
| Address of the CHF | `chf_base_url` | `setting.chf_base_url` | test_pcscf.cpp, node-config-cluster.py |
| Address of the CHF for Diameter | `chf_diameter_host` | `setting.chf_diameter_host` | **none** |
| Port of the CHF for Diameter | `chf_diameter_port` | `setting.chf_diameter_port` | **none** |
| Diameter name of this function | `diameter_origin_host` | `setting.diameter_origin_host` | **none** |
| Diameter realm of this function | `diameter_origin_realm` | `setting.diameter_origin_realm` | **none** |
| Diameter realm of the CHF | `diameter_destination_realm` | `setting.diameter_destination_realm` | **none** |
| Milliseconds that the CHF has to answer over Diameter | `ro_answer_timeout_ms` | `setting.ro_answer_timeout_ms` | **none** |
| Seconds of silence after which the Diameter connection is checked | `diameter_watchdog_seconds` | `setting.diameter_watchdog_seconds` | **none** |
| Rating group of calls; a price for calls names the same | `rating_group` | `setting.rating_group` | node-config-cluster.py |
| Seconds that a call asks for at a time | `requested_seconds` | `setting.requested_seconds` | **none** |
| A call asks for more time this many seconds before its grant ends | `reauthorise_before_seconds` | `setting.reauthorise_before_seconds` | **none** |
| The called customer is charged too, not only the caller | `charge_terminating` | `setting.charge_terminating` | **none** |
| A call goes on without charging when the CHF does not answer; off: it is refused | `continue_uncharged` | `setting.continue_uncharged` | **none** |

## IP Short Message Gateway (`ipsmgw`)

Specifications: TS 23.204, TS 24.341, TS 29.577. Tests that use it: 5.

Interfaces named in its code (its own and those it calls): `nhss-ims-sdm/v1`, `nipsmgw-smservice/v1`, `nudm-uecm/v1`.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| HSS that knows the numbers of a user in the IMS | `hss_base_url` | `setting.hss_base_url` | **none** |
| UDM that hears which users this gateway serves | `udm_base_url` | `setting.udm_base_url` | **none** |
| Address for SIP | `sip_bind_address` | `setting.sip_bind_address` | **none** |
| Port for SIP | `sip_port` | `setting.sip_port` | **none** |
| SIP URI of this gateway; phones send their reports to it, and the S-CSCF's filter criteria name it | `sip_uri` | `setting.sip_uri` | **none** |
| Networks of the own call servers; SIP from anywhere else is not accepted | `sip_trusted_networks` | `sip_trusted_networks` | **none** |
| So many SIP requests are worked on at the same time | `sip_worker_threads` | `setting.sip_worker_threads` | **none** |
| Most registrations that wait for the HSS and the UDM | `max_registers_waiting` | `setting.max_registers_waiting` | **none** |
| Most users in the IMS that this gateway serves | `max_users` | `setting.max_users` | **none** |
| Which way an SMS goes first, for a phone that is in the IMS; the other one is next | `way_to_phones` | `setting.way_to_phones` | **none** |
| How many seconds a phone may need for its report | `phone_report_seconds` | `setting.phone_report_seconds` | **none** |
| Most SMS that wait for a phone at the same time | `max_sms_waiting` | `setting.max_sms_waiting` | **none** |
| How many seconds the SMSF may need for the phone's report; a little more than its own limit | `smsf_answer_seconds` | `setting.smsf_answer_seconds` | **none** |
| Most users with routing information here at the same time | `max_routes` | `setting.max_routes` | **none** |
| How many seconds the routing information of a user stays | `route_seconds` | `setting.route_seconds` | **none** |

## LI Administration Function (`li-admf`)

Specifications: TS 33.127, TS 33.128. Tests that use it: 9.

What it keeps while it runs: PostgreSQL `and`, PostgreSQL `hi1_audit`, PostgreSQL `hi1_object`, PostgreSQL `lipf_task`, PostgreSQL `of`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Port at which authorities hand in warrants | `hi1_port` | `setting.hi1_port` | test_li_admf.cpp, test_li_amf_e2e.cpp |
| Address of the function's database, with login | `database_url` | `setting.database_url` | test_node_config.cpp, test_li_admf.cpp and 3 more |
| Address that the authorities are told | `public_base_url` | `setting.public_base_url` | test_li_admf.cpp, test_li_amf_e2e.cpp |
| Name of this operator towards the authorities | `endpoint_id` | `setting.endpoint_id` | **none** |
| National rules that the messages follow | `national_profile` | `setting.national_profile` | **none** |
| Versions of the ETSI interface that are accepted | `supported_etsi_versions` | `supported_etsi_versions` | **none** |
| Authorities: which certificate belongs to which authority | `lea_bindings` | `lea_bindings` | test_li_admf.cpp, test_li_amf_e2e.cpp |
| Name of this administration function towards the others | `x1_admf_identifier` | `setting.x1_admf_identifier` | **none** |
| Version of the X1 interface | `x1_version` | `setting.x1_version` | **none** |
| Functions that take part in interception: their names, roles and addresses | `network_elements` | `network_elements`, `target_elements` | test_li_amf_e2e.cpp |
| Whether the AMF reports each change of a temporary identity | `poi_identifier_association_events` | `setting.poi_identifier_association_events` | **none** |
| The function can also deliver the content of communication | `cc_capable` | `setting.cc_capable` | test_li_admf_lipf.cpp |
| Seconds between two looks at whether every function has the warrants that it should have | `reconcile_interval_seconds` | `setting.reconcile_interval_seconds` | test_li_amf_e2e.cpp |
| Seconds until a failed order to a function is tried again | `retry_interval_seconds` | `setting.retry_interval_seconds` | **none** |
| Most entries in one answer with a list | `maximum_list_records` | `setting.maximum_list_records` | **none** |
| More content types that a document of a warrant may have | `extra_document_content_types` | `extra_document_content_types` | **none** |
| Seconds between two checks of the connections | `keepalive_interval_seconds` | `setting.keepalive_interval_seconds` | test_li_amf_e2e.cpp |

## Mediation and Delivery Function 2 (`li-mdf`)

Specifications: TS 33.127, TS 33.128. Tests that use it: 5.

What it keeps while it runs: Valkey, under its own keys.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Port for orders of the administration function | `x1_port` | `setting.x1_port` | test_li_amf_e2e.cpp |
| Port for records of the interception points | `x2x3_port` | `setting.x2x3_port` | test_li_amf_e2e.cpp |
| Name of this function towards the administration function | `ne_identifier` | `setting.ne_identifier` | test_li_amf_e2e.cpp |
| Name of the operator and of this function in the records | `network_identifier` | `setting.network_identifier` | **none** |
| Country of the authority that receives the data (two letters) | `delivery_country_code` | `setting.delivery_country_code` | **none** |
| Country of the authority that issued the warrants (two letters) | `authorization_country_code` | `setting.authorization_country_code` | **none** |
| Name of this delivery function in the records | `interception_point_id` | `setting.interception_point_id` | **none** |
| Incoming records: the address, and the largest one that is accepted | `x2x3` | `setting.x2x3` | **none** |
| Delivery of events to the authority: when a lost connection is tried again and how it is kept alive | `hi2` | `hi2` | **none** |
| Checks between the administration function and this one: when silence counts as a loss | `x1_keepalive` | `setting.x1_keepalive` | **none** |

## Mediation and Delivery Function 3 (`li-mdf3`)

Specifications: TS 33.127, TS 33.128. Tests that use it: 3.

What it keeps while it runs: Valkey, under its own keys.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Port for orders of the administration function | `x1_port` | `setting.x1_port` | **none** |
| Port for records of the interception points | `x2x3_port` | `setting.x2x3_port` | **none** |
| Name of this function towards the administration function | `ne_identifier` | `setting.ne_identifier` | **none** |
| Name of the operator and of this function in the records | `network_identifier` | `setting.network_identifier` | **none** |
| Country of the authority that receives the data (two letters) | `delivery_country_code` | `setting.delivery_country_code` | **none** |
| Country of the authority that issued the warrants (two letters) | `authorization_country_code` | `setting.authorization_country_code` | **none** |
| Name of this delivery function in the records | `interception_point_id` | `setting.interception_point_id` | **none** |
| Incoming records: the address, and the largest one that is accepted | `x2x3` | `setting.x2x3` | **none** |
| Checks between the administration function and this one: when silence counts as a loss | `x1_keepalive` | `setting.x1_keepalive` | **none** |
| Delivery of content to the authority: when a lost connection is tried again and how it is kept alive | `hi3` | `hi3` | **none** |
| Form in which content is delivered to the authority: "extended" or "gtpu_packet" | `cc_pdu_form` | `setting.cc_pdu_form` | **none** |

## Location Management Function (`lmf`)

Specifications: TS 38.305, TS 29.572. Tests that use it: 10.

Interfaces named in its code (its own and those it calls): `nlmf-broadcast/v1`, `nlmf-dataexposure/v1`, `nlmf-loc/v1`, `nnrf-nfm/v1`.

What it keeps while it runs: Valkey `data-exposure-subscriptions`, Valkey `location-contexts`, Valkey `up-configs`, Valkey `up-subscriptions`, PostgreSQL `lmf.cell`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address of the function's database, with login | `database_url` | `setting.database_url` | test_location_e2e.cpp |
| Positions of the cells (operators edit it) | screen **Network data, Positions of the cells** | `lmf.cell` | test_location.cpp, test_location_e2e.cpp |
| **MISSING:** Position measured with the radio (NRPPa) and the phone (LPP) (TS 38.455, TS 37.355) | to be made | Valkey: running requests | to be made: not before the cell position works; decided separately |

## Multicast/Broadcast Service Function (`mbsf`)

Specifications: TS 26.502, TS 29.580. Tests that use it: 4.

Interfaces named in its code (its own and those it calls): `mbsf-session-descriptions/v1`, `nmbsf-callback/v1`, `nmbsf-mbs-ud-ingest/v1`, `nmbsf-mbs-us/v1`, `nmbsmf-tmgi/v1`, `nnrf-disc/v1`.

What it keeps while it runs: Valkey `services`, Valkey `sessions`, Valkey `subscriptions`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| First multicast address for broadcasts that do not bring one | `first_group_address` | `setting.first_group_address` | **none** |
| How many addresses from there; each broadcast needs one | `group_addresses` | `setting.group_addresses` | **none** |
| UDP port in the packets of a broadcast | `group_port` | `setting.group_port` | **none** |
| IPv4 address of the sender in those packets; auto: the address of this function | `source_address` | `setting.source_address` | **none** |
| How many seconds before its start a broadcast gets what it needs | `establish_before_seconds` | `setting.establish_before_seconds` | **none** |
| After how many seconds a broadcast that could not start is tried again | `retry_seconds` | `setting.retry_seconds` | **none** |
| Charge the provider for each broadcast that goes on the air (TS 32.254) | `broadcast_charging` | `broadcast_charging` | **none** |
| Most planned broadcasts, and most services | `max_sessions` | `setting.max_sessions` | **none** |
| Most parts in one broadcast, each with its files or stream | `max_distributions_per_session` | `setting.max_distributions_per_session` | **none** |
| Most subscriptions to news of sessions | `max_subscriptions` | `setting.max_subscriptions` | **none** |
| Most news that wait for one subscriber | `max_waiting_notifications` | `setting.max_waiting_notifications` | **none** |
| Time until a notification is sent again, in milliseconds | `notification_retry_ms` | `setting.notification_retry_ms` | test_broadcast.cpp |

## Multicast/Broadcast Session Management Function (`mbsmf`)

Specifications: TS 23.247, TS 29.532. Tests that use it: 3.

Interfaces named in its code (its own and those it calls): `nchf-convergedcharging/v3`, `nmbsmf-callback/v1`, `nmbsmf-mbssession/v1`, `nmbsmf-tmgi/v1`, `nnrf-disc/v1`.

What it keeps while it runs: Valkey `broadcasts`, Valkey `charging`, Valkey `sessions`, Valkey `subscriptions`, Valkey `tmgis`, Valkey `user-plane`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Group identities (TMGI) that it can give out | `tmgi_ranges` | `tmgi_ranges` | **none** |
| Network ID (NID) of a private network; empty: a public one | `nid` | `setting.nid` | **none** |
| How long a group identity is given out for, in seconds | `tmgi_lifetime_seconds` | `setting.tmgi_lifetime_seconds` | test_mbsmf.cpp, node-config-cluster.py |
| Most group identities given out at one time | `max_tmgis` | `setting.max_tmgis` | **none** |
| Most of them for one network function, such as the NEF | `max_tmgis_per_consumer` | `setting.max_tmgis_per_consumer` | node-config-cluster.py |
| Tracking areas that it serves; empty: all of the network | `service_areas` | `service_areas` | test_mbsmf.cpp |
| Who decides the quality of a session: the PCF, or this function by its own qualities | `policy_control` | `setting.policy_control` | test_broadcast.cpp, node-config-cluster.py |
| Qualities of broadcast and multicast services | `mbs_qualities` | `mbs_qualities`, `media_types` | node-config-cluster.py |
| Most of one broadcast or multicast session in Mbit/s; 0: no limit | `mbs_session_max_mbit_per_s` | `setting.mbs_session_max_mbit_per_s` | **none** |
| Frequency selection areas (FSA) of broadcast sessions, one row for each tracking area | `frequency_selection_areas` | `frequency_selection_areas` | **none** |
| Network slice of a broadcast that names none | `default_snssai` | `setting.default_snssai` | **none** |
| 5QI of a broadcast without a quality | `default_five_qi` | `setting.default_five_qi` | node-config-cluster.py |
| Priority of a broadcast without a quality (1 is the highest) | `default_priority` | `setting.default_priority` | **none** |
| Time after which the AMF reports silent base stations (s) | `broadcast_response_seconds` | `setting.broadcast_response_seconds` | test_broadcast.cpp |
| Time until an AMF or a base station is tried again (s) | `broadcast_retry_seconds` | `setting.broadcast_retry_seconds` | test_broadcast.cpp |
| Price of the data of broadcasts (CHF) | `mbs_charging` | `mbs_charging` | test_broadcast.cpp |
| Data of broadcasts: the UPF (N4mb) | `mbs_user_plane` | `mbs_user_plane` | test_broadcast.cpp |
| Most sessions at one time | `max_sessions` | `setting.max_sessions` | **none** |
| Most subscriptions to news of sessions | `max_subscriptions` | `setting.max_subscriptions` | **none** |
| Longest time of a subscription, in seconds | `max_subscription_seconds` | `setting.max_subscription_seconds` | **none** |
| Most news that wait for one subscriber | `max_waiting_notifications` | `setting.max_waiting_notifications` | **none** |
| Time until a notification is sent again, in milliseconds | `notification_retry_ms` | `setting.notification_retry_ms` | test_broadcast.cpp |
| How often it looks for sessions that are over, in milliseconds | `sweep_interval_ms` | `setting.sweep_interval_ms` | test_broadcast.cpp |

## Multicast/Broadcast Service Transport Function (`mbstf`)

Specifications: TS 26.502, TS 29.581. Tests that use it: 6.

Interfaces named in its code (its own and those it calls): `mbstf-objects/v1`, `nmbstf-distsession/v1`.

What it keeps while it runs: Valkey `sessions`, Valkey `subscriptions`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Servers that it may get files from; empty: none | `content_hosts` | `content_hosts` | test_mbstf.cpp, node-config-cluster.py |
| Largest file, in megabytes | `max_object_mbytes` | `setting.max_object_mbytes` | test_mbstf.cpp, node-config-cluster.py |
| How long it waits for a file of a provider, in seconds | `fetch_timeout_seconds` | `setting.fetch_timeout_seconds` | **none** |
| After how many seconds it asks again for a file that it did not get | `fetch_retry_seconds` | `setting.fetch_retry_seconds` | **none** |
| After how many seconds without data it reports that a provider is silent | `silent_provider_seconds` | `setting.silent_provider_seconds` | **none** |
| IPv4 address where providers send their streams to; auto: the address of this function | `ingest_address` | `setting.ingest_address` | **none** |
| First UDP port for streams of providers; each session needs one | `first_ingest_port` | `setting.first_ingest_port` | **none** |
| Data of a file in one packet, in octets | `flute_packet_octets` | `setting.flute_packet_octets` | **none** |
| How often the list of files is sent, in milliseconds | `file_table_interval_ms` | `setting.file_table_interval_ms` | **none** |
| How often a carousel sends its files when it does not say so itself, in milliseconds | `carousel_interval_ms` | `setting.carousel_interval_ms` | **none** |
| Most files in one session | `max_objects_per_session` | `setting.max_objects_per_session` | **none** |
| Most sessions at one time | `max_sessions` | `setting.max_sessions` | test_mbstf.cpp |
| Most subscriptions to news of sessions | `max_subscriptions` | `setting.max_subscriptions` | **none** |
| Longest time of a subscription, in seconds | `max_subscription_seconds` | `setting.max_subscription_seconds` | **none** |
| Most news that wait for one subscriber | `max_waiting_notifications` | `setting.max_waiting_notifications` | **none** |
| Time until a notification is sent again, in milliseconds | `notification_retry_ms` | `setting.notification_retry_ms` | test_broadcast.cpp, test_mbstf.cpp |

## Model Context Protocol server (`mcp-server`)

Specifications: MCP. Tests that use it: 0.

Interfaces named in its code (its own and those it calls): `nnrf-disc/v1`.

What it keeps while it runs: PostgreSQL `pii_access_audit`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address of the database that records who saw personal data | `pii_audit_database_url` | `setting.pii_audit_database_url` | **none** |
| Address of the balance management | `balance_management_base_url` | `setting.balance_management_base_url` | **none** |
| Address of the CHF | `chf_base_url` | `setting.chf_base_url` | **none** |
| Address of the product catalog | `product_catalog_base_url` | `setting.product_catalog_base_url` | **none** |
| AI agents: each agent with the tools that it may use | `agents` | `agents`, `customer_agent`, `tools` and 4 more | **none** |
| Address of the database with products, ratings and bills | `rating_database_url` | `setting.rating_database_url` | **none** |
| Address of the server with the charging records | `cdr_host` | `setting.cdr_host` | **none** |
| Port of the server with the charging records | `cdr_port` | `setting.cdr_port` | **none** |
| Login for the charging records | `cdr_user` | `setting.cdr_user` | **none** |
| Password for the charging records | `cdr_password` | `setting.cdr_password` | **none** |
| Name of the Doris database with the charging records | `cdr_database` | `setting.cdr_database` | **none** |

## Media Function (`mf`)

Specifications: TS 23.228, TS 29.176. Tests that use it: 3.

Interfaces named in its code (its own and those it calls): `nmf-mrm/v1`.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| IPv4 address for the data channels of phones (Mb); auto: the address of this function | `mb_address` | `setting.mb_address` | **none** |
| IPv4 address for the DCSF and applications (MDC1, MDC2); auto: the address of this function | `mdc_address` | `setting.mdc_address` | **none** |
| First UDP port for data channels | `first_media_port` | `setting.first_media_port` | test_mf.cpp |
| How many UDP ports from there; each end of a data channel connection needs one | `media_ports` | `setting.media_ports` | test_mf.cpp |
| Most calls with data channels at the same time | `max_contexts` | `setting.max_contexts` | **none** |
| Longest message on a data channel, in octets | `max_message_octets` | `setting.max_message_octets` | **none** |
| How many seconds a data channel connection may need until it is up | `connection_setup_seconds` | `setting.connection_setup_seconds` | **none** |
| Every how many seconds a silent connection is asked whether it is still there | `heartbeat_seconds` | `setting.heartbeat_seconds` | **none** |
| After how many seconds without a connection the channels of a call are taken back | `unused_context_seconds` | `setting.unused_context_seconds` | **none** |

## Messaging Framework Adaptor Function (`mfaf`)

Specifications: TS 23.288, TS 29.576. Tests that use it: 15.

Interfaces named in its code (its own and those it calls): `mfaf-inbound/v1`, `nmfaf-3dadatamanagement/v1`, `nmfaf-contextmanagement/v1`, `nnrf-nfm/v1`.

What it keeps while it runs: Valkey, under its own keys.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Seconds between two signs of life to the NRF | `nrf_heartbeat_seconds` | `setting.nrf_heartbeat_seconds` | **none** |
| Addresses of the event bus | `event_bus_brokers` | `setting.event_bus_brokers` | test_adrf.cpp, test_dccf.cpp and 2 more |
| Topic on the event bus | `event_bus_topic` | `setting.event_bus_topic` | test_adrf.cpp, test_dccf.cpp and 2 more |
| Name of the group of readers on the event bus; instances that share the work have the same | `event_bus_group_id` | `setting.event_bus_group_id` | test_adrf.cpp, test_dccf.cpp and 2 more |
| Milliseconds that the last messages have to reach the event bus when the function stops | `event_bus_flush_timeout_ms` | `setting.event_bus_flush_timeout_ms` | **none** |
| Milliseconds that one look at the event bus waits for messages | `event_bus_poll_timeout_ms` | `setting.event_bus_poll_timeout_ms` | **none** |
| Seconds for which collected data waits to be fetched | `fetch_buffer_ttl_seconds` | `setting.fetch_buffer_ttl_seconds` | **none** |

## Multimedia Messaging Service Centre (`mmsc`)

Specifications: TS 32.270. Tests that use it: 2.

Interfaces named in its code (its own and those it calls): `nbsf-management/v1`, `nnrf-nfm/v1`, `nudm-sdm/v2`.

What it keeps while it runs: PostgreSQL `mm_message`, PostgreSQL `mm_recipient`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address for phones (MM1) | `mm1_bind_address` | `setting.mm1_bind_address` | node-config-cluster.py |
| Port for phones (MM1, HTTP) | `mm1_port` | `setting.mm1_port` | node-config-cluster.py |
| Requests of phones answered at a time | `mm1_threads` | `setting.mm1_threads` | **none** |
| Most connections of phones | `mm1_max_connections` | `setting.mm1_max_connections` | **none** |
| BSF that knows whose address a phone has | `bsf_base_url` | `setting.bsf_base_url` | test_mmsc.cpp |
| Address of the UDM | `udm_base_url` | `setting.udm_base_url` | test_mmsc.cpp |
| Longest wait for the BSF, the UDM and the CHF (ms) | `timeout_ms` | `setting.timeout_ms` | **none** |
| Data network the phones use for MMS; empty: any | `dnn` | `setting.dnn` | test_mmsc.cpp, node-config-cluster.py |
| Address of the function's database, with login | `database_url` | `setting.database_url` | test_mmsc.cpp, node-config-cluster.py |
| Domain in the Message-ID | `message_id_domain` | `setting.message_id_domain` | **none** |
| Most recipients of a message | `max_recipients` | `setting.max_recipients` | node-config-cluster.py |
| Largest content of a message (octets) | `max_content_octets` | `setting.max_content_octets` | test_mmsc.cpp, node-config-cluster.py |
| Time a message is kept when the sender names none (s) | `default_validity_seconds` | `setting.default_validity_seconds` | **none** |
| Longest time a message is kept (s) | `max_validity_seconds` | `setting.max_validity_seconds` | **none** |
| Time for the phone to confirm a message; it is charged after that all the same (s) | `acknowledge_seconds` | `setting.acknowledge_seconds` | test_mmsc.cpp, node-config-cluster.py |
| Charging at the CHF (N100) | `mms_charging` | `mms_charging` | test_mmsc.cpp |

## MMTel Enabler Server (`mmtel`)

Specifications: TS 23.392, TS 29.392. Tests that use it: 5.

Interfaces named in its code (its own and those it calls): `mmtel-callback/v1`, `mmtel-callcontrol/v1`, `mmtel-dcappcall/v1`, `mmtel-dcappmgmt/v1`, `mmtel-packages/v1`.

What it keeps while it runs: Valkey `applications`, Valkey `calls`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| NEF, which makes and changes the calls | `nef_base_url` | `setting.nef_base_url` | node-config-cluster.py |
| Name of this server at the NEF (afId); in application_functions there, if that is set | `nef_af_id` | `setting.nef_af_id` | **none** |
| Application servers that may use this server | `application_servers` | `application_servers` | test_pcscf.cpp, node-config-cluster.py |
| Who reads the packages for the phones: names in the certificate of the DCSF | `repository_readers` | `repository_readers` | **none** |
| Most data channel applications | `max_applications` | `setting.max_applications` | **none** |
| Largest package of an application, in octets | `max_package_octets` | `setting.max_package_octets` | **none** |
| Most calls at the same time | `max_calls` | `setting.max_calls` | **none** |
| Most calls of one application server at the same time | `max_calls_of_one` | `setting.max_calls_of_one` | **none** |
| Charge the API calls of application functions at the CHF (N44) | `exposure_charging` | `exposure_charging`, `apis`, `charge` and 2 more | **none** |

## Message Gateway (`msggw`)

Specifications: TS 23.554, TS 29.538. Tests that use it: 2.

Interfaces named in its code (its own and those it calls): `cbcf/v1`, `msgg-bgdelivery/v1`, `msgg-l3gdelivery/v1`, `msgg-n3gdelivery/v1`, `msggw/v1`, `msgs-msgdelivery/v1`, `smsc-admin/v1`.

What it keeps while it runs: Valkey `reports`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| MSGin5G server | `msgin5g_base_url` | `setting.msgin5g_base_url` | **none** |
| SMS centre | `smsc_base_url` | `setting.smsc_base_url` | test_msgin5g.cpp |
| Cell broadcast centre (CBCF) | `cbcf_base_url` | `setting.cbcf_base_url` | test_msgin5g.cpp |
| A name in the certificate of the MSGin5G server; only it sends messages here | `server_caller` | `setting.server_caller` | **none** |
| A name in the certificate of the SMS centre; only it sends SMS here | `smsc_caller` | `setting.smsc_caller` | test_msgin5g.cpp |
| Domain of the phones: <number>@<this>; the same as at the MSGin5G server | `sms_domain` | `setting.sms_domain` | test_msgin5g.cpp |
| The number of each application for SMS; the SMS centre has the same numbers | `application_numbers` | `application_numbers` | test_msgin5g.cpp, node-config-cluster.py |
| Platforms of devices that are not phones | `device_platforms` | `device_platforms` | test_msgin5g.cpp, node-config-cluster.py |
| Areas for messages to everyone; phones show such a message as a public warning | `broadcast_areas` | `broadcast_areas`, `tracking_areas` | test_msgin5g.cpp |
| How many seconds the SMS centre or a platform may need; less than the MSGin5G server waits | `device_answer_seconds` | `setting.device_answer_seconds` | **none** |
| How often it asks the SMS centre whether a phone has an SMS, in seconds | `sms_report_seconds` | `setting.sms_report_seconds` | test_msgin5g.cpp |
| Most reports that wait | `max_waiting_reports` | `setting.max_waiting_reports` | **none** |
| How long it waits for a report, in seconds | `max_report_seconds` | `setting.max_report_seconds` | **none** |

## MSGin5G Server (`msgin5g`)

Specifications: TS 23.554, TS 29.538. Tests that use it: 2.

Interfaces named in its code (its own and those it calls): `msgg-bgdelivery/v1`, `msgg-l3gdelivery/v1`, `msgg-n3gdelivery/v1`, `msgs-asregistration/v1`, `msgs-msgdelivery/v1`, `msgs-topiclistevent/v1`, `ss-gm/v1`.

What it keeps while it runs: Valkey `messages`, Valkey `registrations`, Valkey `topic-lists`, Valkey `topics`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| SEAL server that knows the groups | `seal_base_url` | `setting.seal_base_url` | **none** |
| Applications that may send and get messages | `applications` | `applications`, `may_send_to` | test_msgin5g.cpp, node-config-cluster.py |
| Where devices are, by the part of their service ID after the @ | `networks` | `networks` | test_msgin5g.cpp |
| Gateway for messages to everyone in an area | `broadcast_gateway` | `setting.broadcast_gateway` | test_msgin5g.cpp, node-config-cluster.py |
| How many seconds an application or gateway may need to take a message | `recipient_answer_seconds` | `setting.recipient_answer_seconds` | **none** |
| How many messages it delivers at the same time | `delivery_workers` | `setting.delivery_workers` | **none** |
| After how many seconds it tries again to deliver | `retry_seconds` | `setting.retry_seconds` | test_msgin5g.cpp |
| Longest time that a message is kept for a recipient, in seconds | `max_store_seconds` | `setting.max_store_seconds` | **none** |
| Most messages that are kept | `max_stored_messages` | `setting.max_stored_messages` | **none** |
| Most recipients of one message | `max_group_recipients` | `setting.max_group_recipients` | **none** |
| Most applications that are registered | `max_registrations` | `setting.max_registrations` | **none** |
| Longest time of a registration, in seconds | `max_registration_seconds` | `setting.max_registration_seconds` | **none** |
| Most topics | `max_topics` | `setting.max_topics` | **none** |
| Most recipients of one topic | `max_topic_subscribers` | `setting.max_topic_subscribers` | **none** |
| Longest time of a subscription to a topic, in seconds | `max_subscription_seconds` | `setting.max_subscription_seconds` | **none** |
| Charge the API calls of application functions at the CHF (N44) | `exposure_charging` | `exposure_charging`, `apis`, `charge` and 2 more | test_msgin5g.cpp |

## Non-3GPP InterWorking Function (`n3iwf`)

Specifications: TS 23.501, TS 24.502. Tests that use it: 6.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Number of this gateway in the network | `n3iwf_id` | `setting.n3iwf_id` | **none** |
| Name of this gateway | `node_name` | `setting.node_name` | **none** |
| Country code of the network (three digits) | `mcc` | `setting.mcc` | test_amf_namf_aiot_mbs_mt.cpp, test_amf_ngap_handover.cpp |
| Network code of the network (two or three digits) | `mnc` | `setting.mnc` | test_amf_namf_aiot_mbs_mt.cpp, test_amf_ngap_handover.cpp |
| Addresses of the AMFs | `amf_hosts` | `amf_hosts` | **none** |
| Port of the AMF for N2 | `amf_port` | `setting.amf_port` | **none** |
| Seconds until a lost connection to the AMF is tried again | `amf_reconnect_seconds` | `setting.amf_reconnect_seconds` | **none** |
| Tracking areas and slices that the gateway offers | `supported_areas` | `supported_areas`, `slices` | **none** |
| Address at which phones connect; "auto" takes the one of the computer | `ike_address` | `setting.ike_address` | **none** |
| Name that the gateway shows to phones; "auto" takes its address | `ike_identity` | `setting.ike_identity` | **none** |
| Protection of the sign-in: the algorithms towards the phone, the preferred one first | `ike_algorithms` | `ike_algorithms`, `encryption`, `integrity` and 2 more | **none** |
| Encryption of user data: the algorithms towards the phone, the preferred one first | `esp_algorithms` | `esp_algorithms`, `esp_algorithms_encryption`, `esp_algorithms_integrity` | **none** |
| Tell each phone exactly which traffic belongs into its tunnel; off: all of it | `narrow_traffic_selectors` | `setting.narrow_traffic_selectors` | **none** |
| Use the protocol type of the specification in the tunnel to the phone; off: the one that common phones expect | `gre_protocol_type` | `setting.gre_protocol_type` | **none** |
| File with the certificate that phones see | `certificate_path` | `setting.certificate_path` | **none** |
| File with the key of the certificate that phones see | `private_key_path` | `setting.private_key_path` | **none** |
| Network from which each phone gets an address for its signalling | `inner_network` | `setting.inner_network` | **none** |
| Name of the network interface for the signalling of the phones | `inner_interface` | `setting.inner_interface` | **none** |
| Port for the signalling of connected phones | `nas_tcp_port` | `setting.nas_tcp_port` | **none** |
| Address for user data towards the UPF; "auto" takes the one of the computer | `n3_address` | `setting.n3_address` | **none** |
| Memory for packets that wait to be read, in kilobytes | `receive_buffer_kilobytes` | `setting.receive_buffer_kilobytes` | **none** |
| Most phones at a time | `max_phones` | `setting.max_phones` | **none** |
| From this many half-open connections on, a phone must prove its address first, against floods | `cookie_threshold` | `setting.cookie_threshold` | **none** |
| Milliseconds until a message to a phone is repeated the first time | `retransmit_ms` | `setting.retransmit_ms` | **none** |
| How often a message to a phone is repeated | `retransmissions` | `setting.retransmissions` | **none** |
| Seconds that a phone has to finish its connection | `establishment_seconds` | `setting.establishment_seconds` | **none** |
| Seconds of silence after which the gateway checks whether a phone is still there | `liveness_seconds` | `setting.liveness_seconds` | **none** |

## Network Exposure Function (`nef`)

Specifications: TS 23.501, TS 29.522. Tests that use it: 79.

Interfaces named in its code (its own and those it calls): `naanf-akma/v1`, `naf-auth/v1`, `naiotf-aiot/v1`, `namf-evts/v1`, `nbsf-management/v1`, `nhss-ims-ee/v1`, `nhss-ims-uecm/v1`, `nimsas-ipp/v1`, `nimsas-ism/v1`, `nmbsf-mbs-ud-ingest/v1`, `nmbsf-mbs-us/v1`, `nmbsmf-mbssession/v1`, `nmbsmf-tmgi/v1`, `nnef-authentication/v1`, `nnef-callback/v1`, `nnef-dnai-mapping/v1`, `nnef-eas-deployment/v1`, `nnef-ecs-addr-cfg-info/v1`, `nnef-eventexposure/v1`, `nnef-inference/v1`, `nnef-pfdmanagement/v1`, `nnef-smcontext/v1`, `nnef-smservice/v1`, `nnef-traffic-influence-data/v1`, `nnef-training/v1`, `nnef-ueid/v1`, `nnef-vfl-inference/v1`, `nnef-vfl-training/v1`, `nnrf-disc/v1`, `nnrf-nfm/v1`, `nnsacf-slice-ee/v1`, `nnwdaf-analyticsinfo/v1`, `nnwdaf-eventssubscription/v1`, `npcf-bdtpolicycontrol/v1`, `npcf-policyauthorization/v1`, `ntsctsf-asti/v1`, `ntsctsf-qos-tscai/v1`, `nucmf-provisioning/v1`, `nudm-ee/v1`, `nudm-pp/v1`, `nudm-sdm/v2`, `nudr-dr/v2`.

What it keeps while it runs: Valkey, under its own keys.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address of the UDR | `udr_base_url` | `setting.udr_base_url` | test_nef_location.cpp, test_seal_quality.cpp and 1 more |
| Address of the PCF | `pcf_base_url` | `setting.pcf_base_url` | test_li_nef_e2e.cpp, test_seal_places.cpp and 2 more |
| The PCF decides about background data transfers; off: a request is only stored | `background_data_at_pcf` | `setting.background_data_at_pcf` | test_pcf_pdtq_bdt_policy_control.cpp, test_seal_quality.cpp |
| 5G LAN groups of applications are made in the subscriber data; off: a request is only stored | `vn_groups_at_udm` | `setting.vn_groups_at_udm` | test_patch_conformance.cpp |
| Address of the BSF, which knows the PCF of each phone address | `bsf_base_url` | `setting.bsf_base_url` | test_influence_over_scp.cpp |
| Address of the UDM | `udm_base_url` | `setting.udm_base_url` | test_amf_deregistration.cpp, test_amf_ngap_handover.cpp and 6 more |
| Address of the AAnF, for requests of applications about AKMA; empty: they are not offered | `aanf_base_url` | `setting.aanf_base_url` | test_nef_charging.cpp |
| NSACF that reports how full a slice is (N82); empty: not offered | `nsacf_base_url` | `setting.nsacf_base_url` | **none** |
| HSS that watches the data channels of named users for applications (N91) | `hss_base_url` | `setting.hss_base_url` | **none** |
| UCMF that takes the radio capabilities a phone's maker gives (N56); empty: not offered | `ucmf_base_url` | `setting.ucmf_base_url` | test_radio_capability.cpp |
| NWDAF whose analytics applications may ask for (empty: none) | `nwdaf_base_url` | `setting.nwdaf_base_url` | test_seal_quality.cpp |
| What analytics tell an application about the network (N33) | `analytics_exposure` | `analytics_exposure`, `network_area_consumers` | **none** |
| Slice behind each AF service identifier, for AFs that are not told the slice | `af_services` | `af_services` | test_nef_slice_status.cpp |
| AMFs that count the UEs in an area (N51); the numbers are added up; empty: not offered | `amf_base_urls` | `amf_base_urls` | test_amf_ngap_handover.cpp |
| AF identifiers each API caller may use, by the NF instance ID in its token; empty: not checked | `application_functions` | `application_functions` | test_aiotf.cpp, test_broadcast.cpp and 1 more |
| Who may ask for the identifier of the phone at an address, by NF instance ID; empty: nobody | `ue_identity_callers` | `ue_identity_callers` | test_nef_ue_identity.cpp |
| Customer consent to being located (TS 33.501 annex V) | `location_consent` | `location_consent`, `edge_servers` | test_nef_location.cpp |
| Signed location reports: an application can show others where somebody was, and that the operator said so | `signed_location_reports` | `setting.signed_location_reports` | test_nef_charging.cpp |
| Charge the API calls of application functions at the CHF (N44) | `exposure_charging` | `exposure_charging`, `apis`, `charge` and 2 more | test_nef_charging.cpp, test_seal.cpp and 2 more |
| Interception point: switched on or off, and how the administration function reaches it | `li_poi` | `li_poi` | test_li_nef_e2e.cpp, test_li_nwdaf_e2e.cpp |
| Ambient IoT for application functions | `ambient_iot` | `ambient_iot`, `aiotfs`, `areas` and 1 more | test_aiotf.cpp, test_nef_charging.cpp |
| Address of the TSCTSF, for time-critical connections | `tsctsf_base_url` | `setting.tsctsf_base_url` | test_seal_quality.cpp |
| Bit rate of a message to a group of devices on the air, such as 300 Kbps | `group_message_bit_rate` | `setting.group_message_bit_rate` | **none** |
| Longest message to a group of devices (octets) | `group_message_max_octets` | `setting.group_message_max_octets` | **none** |
| How often a message to a group is sent again until its end time (s; 0: only once) | `group_message_repeat_seconds` | `setting.group_message_repeat_seconds` | test_broadcast.cpp |
| Drone traffic systems: the address of each by its name | `uss_base_urls` | `uss_base_urls` | test_nef_uas_uuaa.cpp |
| Address of the drone traffic system for drones that name none; empty: refused | `uss_default_base_url` | `setting.uss_default_base_url` | test_drone_authentication.cpp, test_nef_uas_uuaa.cpp |
| Name in the certificate of each USS, by its address (empty: the host of the address) | `uss_certificate_names` | `uss_certificate_names` | test_drone_authentication.cpp, test_nef_uas_uuaa.cpp |
| Milliseconds that a drone traffic system has to answer | `uss_response_timeout_ms` | `setting.uss_response_timeout_ms` | test_drone_authentication.cpp, test_nef_uas_uuaa.cpp |
| Offer the northbound APIs through CAPIF | `capif` | `capif`, `capif_apis`, `resource_owner_apis` and 2 more | test_adaes_capif.cpp, test_capif_nef.cpp and 1 more |

## Node configuration service (`node-config`)

Specifications: ours. Tests that use it: 12.

Interfaces named in its code (its own and those it calls): `node-config/v1`.

What it keeps while it runs: PostgreSQL `common.history`, PostgreSQL `common.history_change`, PostgreSQL `common.node`, PostgreSQL `common.operator_change`, PostgreSQL `common.row_change`, PostgreSQL `common.table_version`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Addresses of the servers that keep the settings of all functions | `etcd_endpoints` | - | node-config-cluster.py |
| Address of the database with the settings | `settings_database_url` | - | node-config-cluster.py |
| Address of the database with the business tables of the functions | `function_tables_database_url` | - | node-config-cluster.py |
| Certificates that count as operators here | `operators` | - | **none** |

## Network Repository Function (`nrf`)

Specifications: TS 23.501, TS 29.510. Tests that use it: 281.

Interfaces named in its code (its own and those it calls): `nnrf-disc/v1`, `nnrf-nfm/v1`.

What it keeps while it runs: Valkey `profiles`, Valkey `subscriptions`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Check who asks before a token is issued: only a registered function with a matching certificate gets one | `access_token_authorization` | `setting.access_token_authorization` | **none** |
| Seconds between two looks for functions that no longer report | `heartbeat_sweep_interval_seconds` | `setting.heartbeat_sweep_interval_seconds` | test_nrf_shutdown.cpp, node-config-cluster.py |
| This network's PLMNs | `home_plmns` | `home_plmns` | test_nrf_other_networks.cpp, test_nrf_other_networks_rules.cpp and 2 more |
| N27: this network's SEPP, for requests to other networks (empty: straight to the other NRF) | `sepp_base_url` | `setting.sepp_base_url` | test_nrf_other_networks.cpp |
| N27: names in the certificate of this network's SEPP. Only its word is taken for the network that a request comes from | `sepp_certificate_names` | `sepp_certificate_names` | test_nrf_other_networks.cpp |
| N27: networks with a roaming agreement | `partner_networks` | `partner_networks` | test_nrf_other_networks.cpp, test_nrf_other_networks_rules.cpp |

## Network Slice Admission Control Function (`nsacf`)

Specifications: TS 23.501, TS 29.536. Tests that use it: 24.

Interfaces named in its code (its own and those it calls): `nnrf-disc/v1`, `nnrf-nfm/v1`, `nnsacf-nsac/v1`, `nnsacf-slice-ee/v1`.

What it keeps while it runs: Valkey `eac`, Valkey `slices`, Valkey `subscriptions`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| From this fill level of a slice on, phones are counted before they are let in, in per cent | `eac_activation_percent` | `setting.eac_activation_percent` | **none** |
| Limits of slices: the most phones and the most sessions of each | `slices` | `slices` | test_nsacf_hierarchy.cpp, test_nsacf_hierarchy.cpp and 3 more |
| This network's PLMNs | `home_plmns` | `home_plmns` | test_nsacf_hierarchy.cpp, test_nsacf_hierarchy.cpp and 1 more |
| NSAC service area that this NSACF serves (as registered at the NRF) | `nsac_service_area` | `setting.nsac_service_area` | test_nsacf_hierarchy.cpp, test_nsacf_hierarchy.cpp |
| N99: the primary NSACF (empty: this one is the primary, or the only one). With it, the numbers under Slices are not used | `primary_nsacf_base_url` | `setting.primary_nsacf_base_url` | test_nsacf_hierarchy.cpp, test_nsacf_hierarchy.cpp |
| N99: settings of the primary NSACF | `primary` | `primary`, `service_areas` | test_nsacf_hierarchy.cpp, test_nsacf_hierarchy.cpp |
| N97: networks with a roaming agreement | `roaming_partners` | `roaming_partners`, `roaming_partners_slices` | test_nsacf_hierarchy.cpp, test_nsacf_hierarchy.cpp |
| Who may change the slices while this function runs (TS 28.541) | `management` | `management`, `manager_certificate_names` | **none** |

## Network slice management (`nsms`)

Specifications: TS 28.531, TS 28.541. Tests that use it: 2.

What it keeps while it runs: Valkey, under its own keys.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Name of the network that has the slices (DN of a SubNetwork) | `base_dn` | `setting.base_dn` | test_network_slices.cpp |
| Network of this function | `plmn_id` | `setting.plmn_id` | test_network_slices.cpp |
| Consumers that may order network slices, by the names in their certificates | `manager_certificate_names` | `manager_certificate_names` | test_slice_management_e2e.cpp |
| Manager of the 5G core's slice subnets | `core_subnet_manager` | `setting.core_subnet_manager` | test_network_slices.cpp |
| What radio and transport need of a slice's latency; without a value no order may ask for one | `radio_and_transport` | `setting.radio_and_transport` | test_network_slices.cpp |
| Time between two looks at the slice subnets (s) | `reapply_seconds` | `setting.reapply_seconds` | test_slice_management_e2e.cpp |

## Network Slice-specific and SNPN Authentication and Authorization Function (`nssaaf`)

Specifications: TS 23.501, TS 29.526. Tests that use it: 3.

Interfaces named in its code (its own and those it calls): `nnrf-disc/v1`, `nnrf-nfm/v1`, `nnssaaf-aiw/v1`, `nnssaaf-nssaa/v1`, `nudm-uecm/v1`.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| UDM that names the AMF of a phone (N59) | `udm_base_url` | `setting.udm_base_url` | **none** |
| Slices with an AAA server of their owner | `slices` | `slices`, `aaa_servers` | test_external_login.cpp, test_slice_authentication.cpp |
| Companies whose phones log in at their own AAA server (N83) | `realms` | `realms`, `realms_aaa_servers` | test_external_login.cpp |
| Name of this NSSAAF at the AAA servers | `radius_nas_identifier` | `setting.radius_nas_identifier` | **none** |
| Wait for an answer of an AAA server (ms) | `radius_timeout_ms` | `setting.radius_timeout_ms` | test_external_login.cpp, test_slice_authentication.cpp |
| Send a request this many times to each AAA server | `radius_attempts` | `setting.radius_attempts` | **none** |
| Address for messages of AAA servers | `radius_bind_address` | `setting.radius_bind_address` | **none** |
| Port where AAA servers take a slice back | `radius_disconnect_port` | `setting.radius_disconnect_port` | test_external_login.cpp, test_slice_authentication.cpp |
| A login under way is kept for this long (s) | `login_seconds` | `setting.login_seconds` | **none** |
| Logins under way at most | `max_logins` | `setting.max_logins` | **none** |

## Network Slice Selection Function (`nssf`)

Specifications: TS 23.501, TS 29.531. Tests that use it: 20.

Interfaces named in its code (its own and those it calls): `nnrf-disc/v1`, `nnrf-nfm/v1`, `nnssf-nssaiavailability/v1`, `nnssf-nsselection/v2`, `nnwdaf-analyticsinfo/v1`.

What it keeps while it runs: Valkey `slices-of-amfs`, Valkey `subscriptions`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| This network's PLMNs | `home_plmns` | `home_plmns` | test_nrf_other_networks.cpp, node-config-cluster.py |
| N31: this network's SEPP, for requests to other networks (empty: straight to the other NSSF) | `sepp_base_url` | `setting.sepp_base_url` | test_nrf_other_networks.cpp |
| N31: names in the certificate of this network's SEPP. Only its word is taken for the network that a request comes from | `sepp_certificate_names` | `sepp_certificate_names` | test_nrf_other_networks.cpp |
| N31: networks with a roaming agreement | `partner_networks` | `partner_networks` | test_nrf_other_networks.cpp |
| N31: the name of this NSSF for other networks (empty: none) | `inter_plmn_fqdn` | `setting.inter_plmn_fqdn` | test_nrf_other_networks.cpp |
| N31: the address of this network's NRF as other networks know it. Empty: other networks get no answer | `inter_plmn_nrf_api_root` | `setting.inter_plmn_nrf_api_root` | test_nrf_other_networks.cpp |
| Avoid slices with too much load at a registration (N34) | `slice_load` | `setting.slice_load` | test_nssf_slice_load.cpp |
| Slices of this network | `network_slices` | `network_slices`, `amf_sets` | test_amf_reallocation.cpp, test_nrf_other_networks.cpp and 2 more |
| Slices for phones of partner networks (none: only the standard values, as they are) | `slice_mappings` | `slice_mappings`, `mapping_of_nssai` | test_nrf_other_networks.cpp |
| Slices that phones of partner networks may not use | `slice_restrictions` | `slice_restrictions`, `home_plmn_id`, `s_nssai` and 4 more | test_nrf_other_networks.cpp |
| Who may change the slices while this function runs (TS 28.541) | `management` | `management`, `manager_certificate_names` | **none** |

## Network slice subnet management (`nssms`)

Specifications: TS 28.531, TS 28.541. Tests that use it: 2.

What it keeps while it runs: Valkey, under its own keys.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Name of the managed core (DN of a SubNetwork) | `base_dn` | `setting.base_dn` | test_slice_management.cpp |
| Network of this function | `plmn_id` | `setting.plmn_id` | test_slice_management.cpp |
| Consumers that may order slice subnets, by the names in their certificates | `manager_certificate_names` | `manager_certificate_names` | test_slice_management.cpp, test_slice_management_e2e.cpp |
| Functions that get the slices, in the order of the changes | `managed_functions` | `managed_functions` | test_slice_management.cpp |
| What this core can promise; without a value no order may ask for it | `capabilities` | `capabilities`, `tracking_areas` | test_slice_management.cpp |
| Time between two looks at the functions (s) | `reapply_seconds` | `setting.reapply_seconds` | test_slice_management_e2e.cpp |
| Longest reservation of a feasibility check (s) | `max_reservation_seconds` | `setting.max_reservation_seconds` | **none** |

## Non-Seamless WLAN Offload Function (`nswof`)

Specifications: TS 33.501, TS 29.509. Tests that use it: 4.

Interfaces named in its code (its own and those it calls): `nausf-auth/v1`, `nnrf-nfm/v1`.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| AUSF that checks the phones (N60) | `ausf_base_url` | `setting.ausf_base_url` | **none** |
| Wait for the AUSF (ms) | `timeout_ms` | `setting.timeout_ms` | **none** |
| Address for the WLAN access networks (SWa') | `swa_bind_address` | `setting.swa_bind_address` | node-config-cluster.py |
| Port for the WLAN access networks (SWa', Diameter over TCP) | `swa_port` | `setting.swa_port` | node-config-cluster.py |
| SWa' with TLS and certificates of both sides. Without it the keys of the phones cross the network in clear: only inside IPsec | `swa_tls` | `setting.swa_tls` | **none** |
| Diameter identity of this NSWOF (Origin-Host) | `origin_host` | `setting.origin_host` | **none** |
| Diameter realm of this NSWOF; phones and WLANs route by it (TS 23.003 clause 28.7.12) | `origin_realm` | `setting.origin_realm` | **none** |
| WLAN access networks and AAA proxies that may connect: their Origin-Host, which with TLS is also a name in their certificate | `wlan_peers` | `wlan_peers` | test_nswo.cpp, node-config-cluster.py |
| Networks whose subscribers may log in here | `home_plmns` | `home_plmns` | node-config-cluster.py |
| A phone has this long to answer a challenge (s) | `login_seconds` | `setting.login_seconds` | **none** |
| Most logins at the same time | `max_logins` | `setting.max_logins` | **none** |
| The WLAN has to ask again after this time (s); 0: no limit | `session_seconds` | `setting.session_seconds` | **none** |
| Silence of a WLAN before it is asked whether it is still there (s) | `watchdog_seconds` | `setting.watchdog_seconds` | **none** |

## Network Data Analytics Function (`nwdaf`)

Specifications: TS 23.288, TS 29.520. Tests that use it: 58.

Interfaces named in its code (its own and those it calls): `nadrf-datamanagement/v1`, `nadrf-mlmodelmanagement/v1`, `ndccf-datamanagement/v1`, `nnrf-disc/v1`, `nnrf-nfm/v1`, `nnwdaf-analyticsinfo/v1`, `nnwdaf-datamanagement/v1`, `nnwdaf-eventssubscription/v1`, `nnwdaf-mlmodelmonitor/v1`, `nnwdaf-mlmodelprovision/v1`, `nnwdaf-mlmodeltraining/v1`, `nnwdaf-vflinference/v1`, `nnwdaf-vfltraining/v1`, `nsmf-event-exposure/v1`, `nwdaf-inbound/v1`.

What it keeps while it runs: Valkey, under its own keys.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Seconds between two signs of life to the NRF | `nrf_heartbeat_seconds` | `setting.nrf_heartbeat_seconds` | **none** |
| Seconds between two looks for analytics that somebody waits for | `notification_interval_seconds` | `setting.notification_interval_seconds` | test_adrf.cpp, test_li_nwdaf_e2e.cpp and 4 more |
| Kinds of functions whose load is watched when a request names none | `nf_load_default_nf_types` | `nf_load_default_nf_types` | **none** |
| A flow is unusual when it is this many standard deviations above the mean | `abnormal_sigma_threshold` | `setting.abnormal_sigma_threshold` | **none** |
| A flow below this many octets is never reported as unusually large | `abnormal_large_rate_floor_octets` | `setting.abnormal_large_rate_floor_octets` | **none** |
| More sessions of one phone than this count as unusually frequent access | `abnormal_session_count_threshold` | `setting.abnormal_session_count_threshold` | **none** |
| Highest level of an unusual behaviour that is reported | `abnormal_max_exception_level` | `setting.abnormal_max_exception_level` | **none** |
| From this many sessions on, an unusual behaviour is reported with full confidence | `abnormal_confidence_full_at_sessions` | `setting.abnormal_confidence_full_at_sessions` | **none** |
| From charging records to abnormal usage (N23) | `usage_model` | `usage_model` | test_nwdaf_usage_pipeline.cpp |
| Places for prices: what the analytics function tells the CHF about where a customer is | `location_facts` | `location_facts`, `things`, `area` | test_nwdaf_charging_facts.cpp |
| Strange use: switched on or off, and how long a use that looks strange is stopped | `strange_use` | `setting.strange_use` | test_nwdaf_charging_facts.cpp |
| Power that a slice takes without traffic, for the energy figures; an assumption, not a measurement | `energy_static_watts_per_slice` | `setting.energy_static_watts_per_slice` | **none** |
| Energy for each gigabyte that is carried, for the energy figures; an assumption, not a measurement | `energy_joules_per_gigabyte` | `setting.energy_joules_per_gigabyte` | **none** |
| Address of the database with the usage figures | `feature_store_host` | `setting.feature_store_host` | test_nwdaf_phase_a.cpp, test_nwdaf_usage_pipeline.cpp |
| Port of the database with the usage figures | `feature_store_port` | `setting.feature_store_port` | test_nwdaf_phase_a.cpp, test_nwdaf_usage_pipeline.cpp |
| Login for the usage figures | `feature_store_user` | `setting.feature_store_user` | **none** |
| Password for the usage figures | `feature_store_password` | `setting.feature_store_password` | **none** |
| Name of the database with the usage figures for analytics | `feature_store_database` | `setting.feature_store_database` | test_nwdaf_phase_a.cpp |
| An analysis reads at most this many rows | `feature_store_max_rows` | `setting.feature_store_max_rows` | **none** |
| Address of the DCCF, which collects data once for all | `dccf_base_url` | `setting.dccf_base_url` | **none** |
| Data collection: where the analytics function gets its data, and the slices it watches | `data_collection` | `data_collection`, `nrf_status_nf_types`, `slice_quotas` | test_li_nwdaf_e2e.cpp, test_nwdaf_charging_facts.cpp and 1 more |
| Seconds for which collected data waits to be fetched | `fetch_buffer_ttl_seconds` | `setting.fetch_buffer_ttl_seconds` | **none** |
| Requests about one customer: "consumer-checked" refuses them unless the function that asks says that it has checked the consent, "not-enforced" takes all | `user_consent_policy` | `setting.user_consent_policy` | **none** |
| Task of this analytics function: "anlf" analyses, "mtlf" trains models | `role` | `setting.role` | test_nwdaf_invalid_params.cpp, test_nwdaf_ml_training_sub.cpp and 2 more |
| Address of the analytics function that trains models | `mtlf_base_url` | `setting.mtlf_base_url` | **none** |
| Address of the ADRF, which stores analytics data and models | `adrf_base_url` | `setting.adrf_base_url` | **none** |
| Models from the training function: for which analytics they are fetched | `ml_model_provision` | `ml_model_provision`, `events`, `nf_types` | test_nwdaf_usage_pipeline.cpp |
| Training: for which analytics models are trained, and with which data | `mtlf` | `mtlf`, `mtlf_events`, `fl_client` and 2 more | test_nwdaf_invalid_params.cpp, test_nwdaf_ml_training_sub.cpp and 2 more |
| Training of models: the program that does it and when it runs | `training` | `training` | test_nwdaf_usage_pipeline.cpp |
| Accuracy of predictions: how far a prediction may be from what happened, and over which time it is compared | `accuracy_monitoring` | `accuracy_monitoring` | **none** |
| Address of the SMF | `smf_base_url` | `setting.smf_base_url` | **none** |
| Where phones use their data: shares, in percent of a phone's data | `dispersion` | `setting.dispersion` | test_nwdaf_dispersion.cpp |
| Signalling storm: when phones send an AMF too many requests | `signalling_storm` | `signalling_storm` | test_nwdaf_signalling_storm.cpp |
| Congestion experience: when a phone counts as kept waiting much, some or little | `sm_congestion` | `setting.sm_congestion` | test_nwdaf_sm_congestion.cpp |
| Address of the radio measurements; in the lab a simulator. Empty: none are collected | `oam_pm_base_url` | `setting.oam_pm_base_url` | **none** |
| Radio measurements: which of them the analytics function collects | `oam_pm` | `oam_pm`, `jobs`, `measurement_category` | test_nwdaf_sm_congestion_e2e.cpp |
| Radio cells for analytics: their names in the management system and where they are | `oam_cells` | `oam_cells`, `ncgi`, `tai` | test_nwdaf_sm_congestion_e2e.cpp, test_nwdaf_transfer_time.cpp |
| Direction for which the analytics function judges quality: DL is towards the phone, UL from it | `qos_sustainability_direction` | `setting.qos_sustainability_direction` | **none** |
| Congestion: which speed in a cell counts as which level | `user_data_congestion` | `user_data_congestion`, `levels` | test_nwdaf_user_data_congestion.cpp |
| Interception point: switched on or off, and how the administration function reaches it | `li_poi` | `li_poi` | test_li_nwdaf_e2e.cpp |
| Facts for prices: what this function tells the CHF, so that a price can depend on it | `charging_facts` | `charging_facts` | test_nwdaf_charging_facts.cpp |

## Operator console (`oam-gui-bff`)

Specifications: ours. Tests that use it: 5.

Interfaces named in its code (its own and those it calls): `chf-admin/v1`, `node-config/v1`, `provisioning/v1`.

What it keeps while it runs: PostgreSQL `iam.approval_request`, PostgreSQL `iam.audit_event`, PostgreSQL `iam.customer_ownership`, PostgreSQL `iam.login_state`, PostgreSQL `iam.nf_config_version`, PostgreSQL `iam.operator_session`, PostgreSQL `iam.operator_user`, PostgreSQL `iam.order_ownership`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address on which the browsers reach the console | `bind_address` | `setting.bind_address` | node-config-cluster.py |
| Address of the product catalog | `product_catalog_base_url` | `setting.product_catalog_base_url` | **none** |
| Address of the provisioning | `provisioning_base_url` | `setting.provisioning_base_url` | **none** |
| Address of the CHF | `chf_base_url` | `setting.chf_base_url` | node-config-cluster.py |
| Folder with the files of this console | `static_dir` | `setting.static_dir` | **none** |
| File with the certificate that the browsers see | `server_cert_path` | `setting.server_cert_path` | **none** |
| File with the key of that certificate | `server_key_path` | `setting.server_key_path` | **none** |
| File with the authority whose certificates operators' computers need | `operator_ca_path` | `setting.operator_ca_path` | **none** |
| File with the certificate that the console shows to the functions | `client_cert_path` | `setting.client_cert_path` | **none** |
| File with the key of that certificate | `client_key_path` | `setting.client_key_path` | **none** |
| File with the authority of the functions' certificates | `service_ca_path` | `setting.service_ca_path` | **none** |
| Database with the settings of all functions, on the server of the console's own database; empty when it is on another server | `settings_database_name` | `setting.settings_database_name` | **none** |
| Address of the database with operators, rights and the audit trail | `iam_database_url` | `setting.iam_database_url` | **none** |
| Connections to that database that are kept open | `iam_db_pool_size` | `setting.iam_db_pool_size` | **none** |
| Name of this console's chain in the audit trail; each console that runs at the same time needs its own | `audit_chain_key` | `setting.audit_chain_key` | **none** |
| Sign-in of operators: the identity provider, and what counts as a second factor | `oidc` | `oidc`, `mfa_amr`, `mfa_acr` | **none** |
| Settings of other functions: which of them the console may change | `nf_config` | `nf_config`, `editable` | **none** |

## Performance measurements (`oam-pm`)

Specifications: TS 28.532, TS 28.550. Tests that use it: 5.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address under which others reach this function | `advertised_base_url` | `setting.advertised_base_url` | test_nwdaf_oam_collect.cpp, test_oam_pm_simulator.cpp |
| Milliseconds between two steps of the simulation | `tick_interval_ms` | `setting.tick_interval_ms` | test_nwdaf_oam_collect.cpp, test_nwdaf_sm_congestion_e2e.cpp and 1 more |
| Name of the network in the management system | `system_dn` | `setting.system_dn` | **none** |
| First part of the path of the management services | `mns_root` | `setting.mns_root` | **none** |
| Version in the path of the management services | `mns_version` | `setting.mns_version` | **none** |
| Shortest time between two measurements, in seconds | `min_granularity_seconds` | `setting.min_granularity_seconds` | test_nwdaf_oam_collect.cpp, test_nwdaf_sm_congestion_e2e.cpp and 1 more |
| Seconds for which a file with measurements is kept | `file_retention_seconds` | `setting.file_retention_seconds` | **none** |
| Start of the random numbers of the simulation; the same start gives the same figures | `random_seed` | `setting.random_seed` | **none** |
| Most measurement jobs | `max_jobs` | `setting.max_jobs` | test_oam_pm_simulator.cpp |
| Most subscriptions | `max_subscriptions` | `setting.max_subscriptions` | test_oam_pm_simulator.cpp |
| Cells of the simulated radio network | `measured_objects` | `measured_objects`, `five_qis`, `snssais` | test_oam_pm_simulator.cpp |
| Measurements of the simulated radio network: their normal value and how much they vary | `measurements` | `measurements` | test_oam_pm_simulator.cpp |
| Load over the day in the simulated radio network: 24 values from 0 to 1, one for each hour | `daily_profile` | `daily_profile` | test_oam_pm_simulator.cpp |
| Events in the simulated radio network, such as a full cell in the evening | `scenarios` | `scenarios` | test_oam_pm_simulator.cpp |

## Policy Control Function (`pcf`)

Specifications: TS 23.503, TS 29.512. Tests that use it: 86.

Interfaces named in its code (its own and those it calls): `namf-comm/v1`, `nbsf-management/v1`, `nchf-spendinglimitcontrol/v1`, `nnrf-disc/v1`, `nnrf-nfm/v1`, `nnwdaf-eventssubscription/v1`, `npcf-am-policy-control/v1`, `npcf-am-policyauthorization/v1`, `npcf-bdtpolicycontrol/v1`, `npcf-eventexposure/v1`, `npcf-mbspolicyauth/v1`, `npcf-mbspolicycontrol/v1`, `npcf-pdtq-policy-control/v1`, `npcf-policyauthorization/v1`, `npcf-smpolicycontrol/v1`, `npcf-ue-policy-control/v1`, `nudm-sdm/v2`, `nudr-dr/v2`.

What it keeps while it runs: Valkey `access-policies`, Valkey `access-time`, Valkey `am-policies`, Valkey `app-am-contexts`, Valkey `app-bindings`, Valkey `app-rules`, Valkey `app-sessions`, Valkey `bdt-policies`, Valkey `bsf-bindings`, Valkey `bsf-ue-bindings`, Valkey `mbs-app-sessions`, Valkey `mbs-policies`, Valkey `pc-event-subs`, Valkey `pdtq-policies`, Valkey `sm-policies`, Valkey `spending-limit-tracking`, Valkey `ue-policies`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address of the UDR | `udr_base_url` | `setting.udr_base_url` | test_n28_spending_counters.cpp, test_nef_location.cpp and 5 more |
| Address of the CHF | `chf_base_url` | `setting.chf_base_url` | test_amf_deregistration.cpp, test_amf_equipment_check.cpp and 6 more |
| Speed steps and stops: what happens to a customer when a counter of the CHF reaches a status | `policy_counter_actions` | `policy_counter_actions`, `sm_policy_decision`, `sess_rules` and 121 more | test_bff_units.cpp |
| Address of the BSF, which knows the PCF of each phone address | `bsf_base_url` | `setting.bsf_base_url` | test_influence_over_scp.cpp, kept-state.py |
| Seconds until a failed registration at the BSF is tried again | `bsf_retry_seconds` | `setting.bsf_retry_seconds` | **none** |
| Address of the AMF | `amf_base_url` | `setting.amf_base_url` | test_i_smf.cpp, test_nrf_other_networks.cpp |
| Address of the UDM | `udm_base_url` | `setting.udm_base_url` | test_amf_deregistration.cpp, test_amf_ngap_handover.cpp and 5 more |
| Quality on the direct radio link between vehicles | `v2x_pc5_qos_flows` | `v2x_pc5_qos_flows` | **none** |
| Highest speed of a vehicle on the direct radio link, in bits a second | `pc5_link_aggregate_bit_rate_bps` | `setting.pc5_link_aggregate_bit_rate_bps` | **none** |
| Network for which vehicles and drones get their radio policy | `ue_policy_plmn` | `setting.ue_policy_plmn` | **none** |
| Speed limit of a session whose request has none | `default_session_ambr` | `setting.default_session_ambr` | test_pcf_dnn_policy.cpp, node-config-cluster.py |
| Policy for each data network: the rules that a new session gets | `dnn_policy_decisions` | `dnn_policy_decisions`, `dnn_policy_decisions_sm_policy_decision`, `dnn_policy_decisions_sm_policy_decision_pcc_rules` and 76 more | test_pcf_dnn_policy.cpp, test_smf_slice_places.cpp and 1 more |
| How often the PCF asks the UDR for all influence data again | `traffic_influence_resync_seconds` | `setting.traffic_influence_resync_seconds` | **none** |
| Which data networks' traffic an application may move, to which locations, with what QoS and charging | `traffic_influence_policies` | `traffic_influence_policies`, `dnais`, `qos_data` and 1 more | test_traffic_influence.cpp, node-config-cluster.py |
| NWDAF whose analytics the PCF uses (empty: none) | `nwdaf_base_url` | `setting.nwdaf_base_url` | test_nwdaf_usage_pipeline.cpp, test_seal_quality.cpp |
| How often the PCF renews its subscription at the NWDAF | `analytics_resync_seconds` | `setting.analytics_resync_seconds` | node-config-cluster.py |
| What the PCF does when the NWDAF reports abnormal behaviour of a subscriber (N23) | `analytics_actions` | `analytics_actions`, `dnns` | test_pcf_analytics.cpp, test_nwdaf_usage_pipeline.cpp |
| Quality of calls: what voice and video get | `media_component_policies` | `media_component_policies`, `media_component_policies_qos_data`, `media_component_policies_charging_data` | test_pcf_media_policy.cpp |
| Quality by name: what an application gets when it asks for a quality such as v2x-high | `qos_reference_policies` | `qos_reference_policies`, `qos_reference_policies_qos_data` | test_pcf_media_policy.cpp |
| Background data: the time windows that are offered, and how often bookings are looked at | `background_data` | `background_data`, `windows` | test_pcf_pdtq_bdt_policy_control.cpp |
| Facts for prices: what this function tells the CHF, so that a price can depend on it | `charging_facts` | `charging_facts` | test_pcf_pdtq_bdt_policy_control.cpp, test_vae.cpp |
| Radio priority by session (N43) | `access_policies` | `access_policies`, `sessions` | test_access_policies.cpp, test_amf_deregistration.cpp |
| This network's PLMNs | `home_plmns` | `home_plmns` | test_nrf_other_networks.cpp, node-config-cluster.py |
| N24: this network's SEPP, for requests to other networks (empty: straight to the other PCF) | `sepp_base_url` | `setting.sepp_base_url` | test_nrf_other_networks.cpp |
| N24: names in the certificate of this network's SEPP. Only its word is taken for the network that a request comes from | `sepp_certificate_names` | `sepp_certificate_names` | test_nrf_other_networks.cpp |
| N24: networks with a roaming agreement | `partner_networks` | `partner_networks` | test_nrf_other_networks.cpp |
| N24: the name of this PCF for other networks, which need it to reach it (empty: none) | `inter_plmn_fqdn` | `setting.inter_plmn_fqdn` | test_nrf_other_networks.cpp |
| Qualities of broadcast and multicast services | `mbs_qualities` | `mbs_qualities`, `media_types` | node-config-cluster.py |
| Most of one broadcast or multicast session in Mbit/s; 0: no limit | `mbs_session_max_mbit_per_s` | `setting.mbs_session_max_mbit_per_s` | **none** |
| **MISSING:** Speed of a session without a policy (TS 23.503) | to be made | settings: default session speed | to be made: the value set is in the decision |

## Proxy Call Session Control Function (`pcscf`)

Specifications: TS 23.228, TS 24.229. Tests that use it: 19.

Interfaces named in its code (its own and those it calls): `nbsf-management/v1`, `nnrf-nfm/v1`, `npcf-policyauthorization/v1`.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address of the BSF, which knows the PCF of each phone address | `bsf_base_url` | `setting.bsf_base_url` | **none** |
| Data network for calls | `ims_dnn` | `setting.ims_dnn` | **none** |
| So many requests for quality are worked on at the same time | `policy_worker_threads` | `setting.policy_worker_threads` | **none** |
| A call may go on without its own quality when the PCF or the BSF does not answer | `call_without_qos` | `setting.call_without_qos` | test_pcscf.cpp |
| Address towards the phones; "auto" takes the one of the computer. It must be exact, because the protection of the connection names it | `gm_address` | `setting.gm_address` | **none** |
| Port for the first registration of a phone | `gm_port` | `setting.gm_port` | **none** |
| Port for the protected connection of phones | `gm_protected_server_port` | `setting.gm_protected_server_port` | **none** |
| Ports from which protected requests go to the phones | `gm_protected_client_ports` | `gm_protected_client_ports` | **none** |
| Protection of calls between phone and network: "kernel" uses the operating system, other values are for tests | `ipsec` | `setting.ipsec` | test_pcscf.cpp |
| Algorithms for the protection of calls, the preferred one first | `ipsec_algorithms` | `ipsec_algorithms` | **none** |
| Seconds that a phone has to answer the question for its identity | `reg_await_auth_seconds` | `setting.reg_await_auth_seconds` | **none** |
| Most protected connections to phones | `max_security_association_sets` | `setting.max_security_association_sets` | **none** |
| Address for SIP towards the core | `sip_core_bind_address` | `setting.sip_core_bind_address` | **none** |
| Port for SIP towards the core | `sip_core_port` | `setting.sip_core_port` | **none** |
| SIP address that the core uses for this server | `sip_core_uri` | `setting.sip_core_uri` | **none** |
| Networks of the own call servers; SIP from anywhere else is not accepted | `sip_trusted_networks` | `sip_trusted_networks` | test_scscf.cpp, node-config-cluster.py |
| Most SIP transactions at a time | `sip_max_transactions` | `setting.sip_max_transactions` | **none** |
| Most calls and registrations that are followed at a time | `max_dialogs` | `setting.max_dialogs` | **none** |
| Name of this network towards the home network of a caller | `visited_network_id` | `setting.visited_network_id` | **none** |
| Name of this network in charging records of calls | `network_ioi` | `setting.network_ioi` | **none** |
| Addresses of the I-CSCFs | `icscfs` | `icscfs` | **none** |
| Milliseconds that the I-CSCF has to answer | `icscf_response_timeout_ms` | `setting.icscf_response_timeout_ms` | **none** |

## Product Catalog Management (`product-catalog`)

Specifications: TMF620. Tests that use it: 30.

What it keeps while it runs: PostgreSQL `product_catalog.audit_record`, PostgreSQL `product_catalog.bundled_offering`, PostgreSQL `product_catalog.bundled_specification`, PostgreSQL `product_catalog.char_value_specification`, PostgreSQL `product_catalog.offering_agreement`, PostgreSQL `product_catalog.offering_category`, PostgreSQL `product_catalog.offering_channel`, PostgreSQL `product_catalog.offering_market_segment`, PostgreSQL `product_catalog.offering_price_ref`, PostgreSQL `product_catalog.offering_relationship`, PostgreSQL `product_catalog.offering_term`, PostgreSQL `product_catalog.price_relationship`, PostgreSQL `product_catalog.price_tax_item`, PostgreSQL `product_catalog.prod_spec_char_value_use`, PostgreSQL `product_catalog.product_offering`, PostgreSQL `product_catalog.product_offering_price`, PostgreSQL `product_catalog.product_spec_characteristic`, PostgreSQL `product_catalog.product_specification`, PostgreSQL `product_catalog.spec_candidate_ref`, PostgreSQL `product_catalog.spec_related_party`, PostgreSQL `product_catalog.spec_relationship`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address of the function's database, with login | `database_url` | `setting.database_url` | test_customer_orders.cpp, test_mmsc.cpp and 2 more |

## Product ordering and activation (`provisioning`)

Specifications: TMF622. Tests that use it: 45.

Interfaces named in its code (its own and those it calls): `internal-balance/v1`, `internal-customer/v1`, `oam-provisioning/v1`, `provisioning/v1`.

What it keeps while it runs: PostgreSQL `orchestration.order_state_history`, PostgreSQL `orchestration.product_order`, PostgreSQL `orchestration.product_order_item`, PostgreSQL `orchestration.provisioning_task`, PostgreSQL `orchestration.resource_order`, PostgreSQL `orchestration.service_order`, PostgreSQL `orchestration.tmf640_service`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address of the database with the state of orders | `orchestration_database_url` | `setting.orchestration_database_url` | test_customer_orders.cpp, test_udr_oam_provisioning.cpp |
| How often products bought for a time are looked for that have ended; a pass can last this much longer | `product_end_check_seconds` | `setting.product_end_check_seconds` | **none** |
| Address of the product catalog | `product_catalog_base_url` | `setting.product_catalog_base_url` | test_nrf_other_networks.cpp |
| How long an answer of the product catalogue is used again; a new price counts for orders after this time (0: asked each time) | `product_catalog_keep_seconds` | `setting.product_catalog_keep_seconds` | **none** |
| Address of the subscriber management | `subscriber_management_base_url` | `setting.subscriber_management_base_url` | **none** |
| Address of the balance management | `balance_management_base_url` | `setting.balance_management_base_url` | test_nrf_other_networks.cpp |
| Address of the UDR | `udr_base_url` | `setting.udr_base_url` | test_customer_orders.cpp, test_nef_location.cpp and 4 more |
| Network in which new customers are entered | `serving_plmn_id` | `setting.serving_plmn_id` | test_customer_orders.cpp, test_nef_location.cpp and 3 more |
| Authentication of new customers: the method and the first values that are written for a new SIM | `authentication` | `setting.authentication` | test_customer_orders.cpp, test_nef_location.cpp and 3 more |
| Network slices as TMF640 services (without it: none) | `network_slices` | `setting.network_slices` | test_network_slices.cpp, test_nrf_other_networks.cpp and 1 more |
| Network profiles for new customers: slices, data network and speed that a product can name | `network_profiles` | `network_profiles`, `snssais` | test_customer_orders.cpp, test_nef_location.cpp and 3 more |

## Roaming and interconnect agreements (`roaming-interconnect`)

Specifications: TMF651. Tests that use it: 5.

What it keeps while it runs: PostgreSQL `roaming.audit_record`, PostgreSQL `roaming.interconnect_agreement`, PostgreSQL `roaming.roaming_cdr_file`, PostgreSQL `subscriber_mgmt.agreement`, PostgreSQL `subscriber_mgmt.agreement_associated`, PostgreSQL `subscriber_mgmt.agreement_authorization`, PostgreSQL `subscriber_mgmt.agreement_characteristic`, PostgreSQL `subscriber_mgmt.agreement_engaged_party`, PostgreSQL `subscriber_mgmt.agreement_item`, PostgreSQL `subscriber_mgmt.agreement_item_offering`, PostgreSQL `subscriber_mgmt.agreement_item_product`, PostgreSQL `subscriber_mgmt.agreement_term_or_condition`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address of the function's database, with login | `database_url` | `setting.database_url` | **none** |

## Service Communication Proxy (`scp`)

Specifications: TS 23.501, TS 29.500. Tests that use it: 9.

Interfaces named in its code (its own and those it calls): `nnrf-disc/v1`, `nnrf-nfm/v1`, `nscp-ee/v1`, `nudm-sdm/v2`.

What it keeps while it runs: Valkey `subscriptions`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Name of this SCP in the Via and Server headers | `fqdn` | `setting.fqdn` | **none** |
| Requests of other NFs under way at the same time, plus 8 | `relay_threads` | `setting.relay_threads` | **none** |

## Serving Call Session Control Function (`scscf`)

Specifications: TS 23.228, TS 24.229. Tests that use it: 20.

Interfaces named in its code (its own and those it calls): `nhss-ims-sdm/v1`, `nhss-ims-ueau/v1`, `nhss-ims-uecm/v1`, `nnrf-nfm/v1`.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address of the HSS | `hss_base_url` | `setting.hss_base_url` | **none** |
| Address for SIP | `sip_bind_address` | `setting.sip_bind_address` | **none** |
| Port for SIP | `sip_port` | `setting.sip_port` | **none** |
| SIP address at which this server gets calls | `sip_route_uri` | `setting.sip_route_uri` | **none** |
| Networks of the own call servers; SIP from anywhere else is not accepted | `sip_trusted_networks` | `sip_trusted_networks` | test_scscf.cpp |
| So many SIP requests are worked on at the same time | `sip_worker_threads` | `setting.sip_worker_threads` | **none** |
| So many SIP requests can wait | `sip_max_pending_requests` | `setting.sip_max_pending_requests` | **none** |
| Most SIP transactions at a time | `sip_max_transactions` | `setting.sip_max_transactions` | **none** |
| Most calls and registrations that are followed at a time | `max_dialogs` | `setting.max_dialogs` | **none** |
| Addresses of the I-CSCFs | `icscfs` | `icscfs` | **none** |
| Name of this S-CSCF in SIP | `server_name` | `setting.server_name` | test_icscf.cpp |
| Name of the home network for calls (IMS domain) | `home_network` | `setting.home_network` | **none** |
| Shortest registration of a phone, in seconds | `min_expires_seconds` | `setting.min_expires_seconds` | **none** |
| Longest registration of a phone, in seconds | `max_expires_seconds` | `setting.max_expires_seconds` | **none** |
| Most registered customers | `max_registered_users` | `setting.max_registered_users` | **none** |
| Most subscriptions to the registration of one customer | `max_reg_event_subscriptions_per_user` | `setting.max_reg_event_subscriptions_per_user` | **none** |
| Milliseconds that an application server has to answer a SIP request | `as_answer_timeout_ms` | `setting.as_answer_timeout_ms` | **none** |
| Which requests go to which application server, by the set numbers in the HSS profiles | `shared_ifc_sets` | `shared_ifc_sets`, `ifcs`, `trigger` and 3 more | test_pcscf.cpp, test_scscf_calls.cpp |

## Service Enabler Architecture Layer Server (`seal`)

Specifications: TS 23.434, TS 29.549. Tests that use it: 11.

Interfaces named in its code (its own and those it calls): `seal-callback/v1`, `ss-events/v1`, `ss-gm/v1`, `ss-ipp/v1`, `ss-kir/v1`, `ss-kpp/v1`, `ss-lair/v1`, `ss-lhie/v1`, `ss-lr/v1`, `ss-nra/v1`, `ss-nrm/v1`, `ss-upr/v1`, `ss-vsac/v1`, `ss-vsd/v1`.

What it keeps while it runs: Valkey `area-events`, Valkey `areas`, Valkey `background`, Valkey `events`, Valkey `followed`, Valkey `groups`, Valkey `keys`, Valkey `monitoring`, Valkey `own-users`, Valkey `place-history`, Valkey `place-reports`, Valkey `quality`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Most groups | `max_groups` | `setting.max_groups` | **none** |
| Most subscriptions | `max_subscriptions` | `setting.max_subscriptions` | **none** |
| Most service areas | `max_service_areas` | `setting.max_service_areas` | **none** |
| Places kept for one request, the oldest goes | `history_max_places` | `setting.history_max_places` | **none** |
| Days that a place is kept | `history_keep_days` | `setting.history_keep_days` | **none** |
| Services of vertical applications, with their servers and users | `val_services` | `val_services`, `servers`, `users` and 2 more | seal_testing.hpp, node-config-cluster.py |
| Other SEAL servers that may ask for the users of every service; empty: nobody | `seal_servers` | `seal_servers` | seal_testing.hpp |
| Where the cells are: the coordinates of a phone in one | `cells` | `cells` | test_seal_places.cpp |
| Qualities that an application server can order by name | `qualities` | `qualities` | test_seal_quality.cpp |
| What a rating group of background data costs, to choose the cheapest offer | `background_costs` | `background_costs` | test_seal_quality.cpp |
| Measure the data rates of watched users each so many seconds | `measure_every_seconds` | `setting.measure_every_seconds` | **none** |
| Most users that an application server can bring in one configuration | `max_users_of_configuration` | `setting.max_users_of_configuration` | **none** |
| Most keys of services and users | `max_keys` | `setting.max_keys` | **none** |
| Largest key, in characters of Base64 | `max_key_characters` | `setting.max_key_characters` | **none** |
| Address of the NEF, for 5G LAN groups, places and quality (empty: none) | `nef_base_url` | `setting.nef_base_url` | test_seal_identity.cpp, node-config-cluster.py |
| Name of this server as an application function at the NEF | `nef_af_id` | `setting.nef_af_id` | **none** |
| Domain of the group names towards the network | `external_group_domain` | `setting.external_group_domain` | **none** |
| Charge the API calls of application functions at the CHF (N44) | `exposure_charging` | `exposure_charging`, `apis`, `charge` and 2 more | test_msgin5g.cpp, test_seal.cpp |
| Offer the northbound APIs through CAPIF | `capif` | `capif`, `capif_apis`, `resource_owner_apis` and 2 more | **none** |

## Security Edge Protection Proxy (`sepp`)

Specifications: TS 33.501, TS 29.573. Tests that use it: 8.

Interfaces named in its code (its own and those it calls): `n32c-handshake/v1`, `n32f-forward/v1`, `nnrf-nfm/v1`, `nsepp-telescopic/v1`, `nudm-sdm/v2`.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Port for partner networks | `n32_port` | `setting.n32_port` | test_nrf_other_networks.cpp, test_sepp_e2e.cpp |
| Name of this function in the network | `fqdn` | `setting.fqdn` | test_sepp_topology.cpp, test_nrf_other_networks.cpp and 2 more |
| File with the certificate of this function | `cert_path` | `setting.cert_path` | test_nrf_other_networks.cpp, test_sepp_e2e.cpp |
| File with the key of this function | `key_path` | `setting.key_path` | test_nrf_other_networks.cpp, test_sepp_e2e.cpp |
| Authorities of partners: whose certificates are accepted for which network | `trust_anchors` | `trust_anchors`, `roots`, `plmns` | test_nrf_other_networks.cpp, test_sepp_e2e.cpp |
| Country code of the network (three digits) | `mcc` | `setting.mcc` | test_sepp_trust_anchors.cpp, test_nrf_other_networks.cpp and 3 more |
| Network code of the network (two or three digits) | `mnc` | `setting.mnc` | test_sepp_trust_anchors.cpp, test_nrf_other_networks.cpp and 3 more |
| Purposes for which partners may use the roaming connection | `allowed_purposes` | `allowed_purposes` | **none** |
| Protection that is offered to partners: TLS, or PRINS for connections over an exchange | `security_capabilities` | `security_capabilities` | test_sepp_e2e.cpp |
| Protection towards partners: which parts of a message are hidden and which may be changed on the way | `protection_policy` | `protection_policy`, `api_ie_mapping`, `ie` and 2 more | **none** |
| Seconds until a failed connection to a partner is tried again | `handshake_retry_seconds` | `setting.handshake_retry_seconds` | **none** |
| Most names of partner functions that are remembered | `telescopic_table_max` | `setting.telescopic_table_max` | **none** |
| File with the key that hides the names of our functions from partners; without it they are not hidden | `topology_key_file` | `setting.topology_key_file` | **none** |
| Name endings of the own network; partners never see such names | `internal_domains` | `internal_domains` | **none** |
| Most requests in a second from one partner network | `partner_requests_per_second` | `setting.partner_requests_per_second` | test_sepp_e2e.cpp |
| Partner networks: their gateways, and which of our services each may use | `peers` | `peers`, `allowed_services` | test_nrf_other_networks.cpp, test_sepp_e2e.cpp and 1 more |
| Own functions that partners may reach: their name outside and their address inside | `local_nf_routes` | `local_nf_routes` | test_nrf_other_networks.cpp, test_sepp_e2e.cpp |

## Session Management Function (`smf`)

Specifications: TS 23.501, TS 29.502. Tests that use it: 153.

Interfaces named in its code (its own and those it calls): `namf-comm/v1`, `nchf-convergedcharging/v3`, `neasdf-dnscontext/v1`, `nnrf-disc/v1`, `nnrf-nfm/v1`, `nnsacf-nsac/v1`, `npcf-smpolicycontrol/v1`, `nsmf-callback/v1`, `nsmf-event-exposure/v1`, `nsmf-nidd/v1`, `nsmf-pdusession/v1`, `nudm-sdm/v2`, `nupf-ee/v1`.

What it keeps while it runs: Valkey `blocked`, Valkey `charging`, Valkey `chf-requests`, Valkey `contexts`, Valkey `n4`, Valkey `slice-places`, Valkey `subscriptions`, Valkey `vn-groups`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Port of the UPFs for N4 | `upf_pfcp_port` | `setting.upf_pfcp_port` | test_i_smf.cpp, test_nrf_other_networks.cpp |
| Seconds between heartbeats to each UPF | `upf_heartbeat_seconds` | `setting.upf_heartbeat_seconds` | test_smf_no_grant.cpp |
| Refuse a session when no UPF can carry it | `require_upf` | `setting.require_upf` | spawn_guard.hpp, test_smf_no_grant.cpp and 1 more |
| Address for N4 | `pfcp_bind_address` | `setting.pfcp_bind_address` | test_smf_n4_identity.cpp, node-config-cluster.py |
| Port for N4 | `pfcp_bind_port` | `setting.pfcp_bind_port` | test_i_smf.cpp, test_nrf_other_networks.cpp and 1 more |
| Address that the other side of N4 is told; "auto" takes the one that is used towards it | `pfcp_advertised_ipv4` | `setting.pfcp_advertised_ipv4` | test_smf_n4_identity.cpp, node-config-cluster.py |
| N16 and N47: networks with a roaming agreement | `partner_networks` | `partner_networks` | test_nrf_other_networks.cpp, test_visited_charging.cpp |
| N16 and N47: this network's SEPP, for requests to other networks (empty: straight to the other network) | `sepp_base_url` | `setting.sepp_base_url` | test_nrf_other_networks.cpp |
| N16: this SMF's address for the SMFs of other networks, a name that their SEPP can send here (empty: self_base_url) | `inter_plmn_api_root` | `setting.inter_plmn_api_root` | test_nrf_other_networks.cpp |
| Address of the PCF | `pcf_base_url` | `setting.pcf_base_url` | test_i_smf.cpp, test_nrf_other_networks.cpp |
| Address of the NSACF, which limits the phones and sessions of a slice | `nsacf_base_url` | `setting.nsacf_base_url` | test_nsacf_hierarchy.cpp, test_smf_slice_places.cpp |
| Address of the AMF | `amf_base_url` | `setting.amf_base_url` | test_i_smf.cpp, test_nrf_other_networks.cpp |
| Address of the CHF | `chf_base_url` | `setting.chf_base_url` | test_amf_deregistration.cpp, test_broadcast.cpp and 5 more |
| Address of the UDM | `udm_base_url` | `setting.udm_base_url` | test_amf_deregistration.cpp, test_amf_ngap_handover.cpp and 2 more |
| Who gets a data session: those with a subscription at the UDM that is not barred, or all | `session_admission` | `setting.session_admission` | spawn_guard.hpp |
| User data on the radio, for subscriptions without a policy of their own | `up_security` | `up_security` | **none** |
| Seconds between two reports about the quality of sessions | `qos_mon_interval_seconds` | `setting.qos_mon_interval_seconds` | **none** |
| So many usage reports are sent at the same time | `charging_update_workers` | `setting.charging_update_workers` | **none** |
| So many usage reports can wait for the CHF | `charging_update_queue_bound` | `setting.charging_update_queue_bound` | **none** |
| Sessions are charged. Off only for a network without a CHF: then nobody pays and there is no quota | `charging_enabled` | `setting.charging_enabled` | no_charging.hpp, test_i_smf.cpp and 1 more |
| How often a report without an answer is sent again | `charging_update_retries` | `setting.charging_update_retries` | **none** |
| Seconds until the CHF is asked again after it did not answer | `charging_retry_seconds` | `setting.charging_retry_seconds` | test_smf_no_grant.cpp |
| A session asks for more when this much of its grant is used, in per cent | `quota_threshold_percent` | `setting.quota_threshold_percent` | test_smf_no_grant.cpp, node-config-cluster.py |
| A session without a grant reports its use after this many octets, and asks for quota again | `no_grant_report_octets` | `setting.no_grant_report_octets` | **none** |
| The same for a session that is charged by time, in seconds | `no_grant_report_seconds` | `setting.no_grant_report_seconds` | **none** |
| Seconds until a session that was refused quota asks again | `no_quota_retry_seconds` | `setting.no_quota_retry_seconds` | test_smf_no_grant.cpp, test_bff_units.cpp |
| Whether a usage report counts from the start of the session ("cumulative") or since the last report. SMF and UPF must have the same, and the CHF must fit it | `usage_reporting_mode` | `setting.usage_reporting_mode` | **none** |
| So many of these notices are worked on at the same time | `dl_report_workers` | `setting.dl_report_workers` | **none** |
| So many notices of waiting data for sleeping phones can queue | `dl_report_queue_bound` | `setting.dl_report_queue_bound` | **none** |
| Seconds without traffic after which time is no longer charged; 0: time runs from the first packet to the end | `usage_inactivity_detection_time_s` | `setting.usage_inactivity_detection_time_s` | **none** |
| Home networks subscribers are recognised by: this network's own first, then roaming partners' | `home_plmns` | `home_plmns` | test_nrf_other_networks.cpp, test_nsacf_hierarchy.cpp and 2 more |
| Slices and data networks this SMF serves (none: any) | `served_slices` | `served_slices`, `dnns` | **none** |
| N16a: tracking areas this SMF serves (none: all; needs served_slices). Outside the area of the SMFs of a data network, an SMF that serves the area passes the session on to them | `served_tais` | `served_tais` | **none** |
| IPv4 addresses for phones: one range for each data network | `ue_ipv4_pools` | `ue_ipv4_pools` | **none** |
| IPv6: pool per data network, each PDU session gets a /64 of it (empty: IPv4 only) | `ue_ipv6_prefix_pools` | `ue_ipv6_prefix_pools` | **none** |
| 5G VN groups (N19): data networks whose phones reach each other, at one UPF or several | `vn_groups` | `vn_groups` | test_vn_groups.cpp |
| Congestion: how many new sessions a data network or a slice may have, and how long phones wait | `congestion_control` | `congestion_control` | test_smf_congestion.cpp, test_nwdaf_charging_facts.cpp and 2 more |
| A phone changes its base station | `handover` | `setting.handover` | test_amf_ngap_handover.cpp, test_smf_handover.cpp |
| N4-u: Router Advertisements to phones with IPv6, through the UPF | `n4u` | `setting.n4u` | test_i_smf.cpp, test_ipv6_session.cpp and 2 more |
| Call servers: the data network for calls and the addresses that phones get for it | `pcscf` | `pcscf`, `ipv4_addresses` | test_smf_pcscf_epco.cpp, node-config-cluster.py |
| DNS servers that phones get, by DNN | `dns` | `dns` | test_smf_edge_discovery.cpp, node-config-cluster.py |
| NEF that asks the USS of a drone (N29) | `nef_base_url` | `setting.nef_base_url` | node-config-cluster.py |
| Authenticate drones when they set up a session (N29) | `uas` | `uas`, `services` | test_drone_authentication.cpp, test_uas_core.cpp |
| Servers at the edge (N88, N88a) | `edge_discovery` | `edge_discovery`, `edge_discovery_dnns`, `sites` and 3 more | test_smf_edge_discovery.cpp, test_i_smf.cpp and 1 more |
| Interception point: switched on or off, and how the administration function reaches it | `li_poi` | `li_poi` | test_li_amf_e2e.cpp, test_li_chf_e2e.cpp and 2 more |
| Facts for prices: what this function tells the CHF, so that a price can depend on it | `charging_facts` | `charging_facts` | test_nwdaf_charging_facts.cpp |
| **MISSING:** Speed of a session without a policy (TS 23.501 5.7.2.6) | to be made | settings: default session speed | to be made: the value set is given to phone and UPF |

## Short Message Service Centre (`smsc`)

Specifications: TS 23.040, TS 23.540. Tests that use it: 8.

Interfaces named in its code (its own and those it calls): `niwmsc-smservice/v1`, `nnrf-nfm/v1`, `nsmsf-sms/v2`, `nudm-ee/v1`, `nudm-sdm/v2`, `nudm-uecm/v1`, `smsc-admin/v1`, `smsc-callbacks/v1`.

What it keeps while it runs: PostgreSQL `sms_alert`, PostgreSQL `sms_message`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address of the UDM | `udm_base_url` | `setting.udm_base_url` | test_smsf_udm_registration.cpp |
| Address of the SMSF | `smsf_base_url` | `setting.smsf_base_url` | test_service_traffic.cpp |
| Address of the function's database, with login | `database_url` | `setting.database_url` | test_smsc_e2e.cpp, test_bff_security.cpp |
| Number of the message centre, as phones see it | `sc_address` | `setting.sc_address` | **none** |
| Messages of the operator to customers: switched on or off, and the number they come from | `operator_messages` | `setting.operator_messages` | test_smsc_e2e.cpp |
| Numbers of applications: an SMS to one goes to the application, and SMS can come from it | `application_numbers` | `application_numbers` | test_msgin5g.cpp |
| Delivery of messages: how many at a time, how often a phone is tried again, and for how long | `delivery` | `delivery` | test_smsc_e2e.cpp |
| Validity of messages: for how long a message is tried when it names no time, and at most | `validity` | `setting.validity` | **none** |

## Short Message Service Function (`smsf`)

Specifications: TS 23.540, TS 29.540. Tests that use it: 33.

Interfaces named in its code (its own and those it calls): `namf-comm/v1`, `namf-mt/v1`, `niwmsc-smservice/v1`, `nnrf-disc/v1`, `nnrf-nfm/v1`, `nsmsf-sms/v2`, `nudm-sdm/v2`, `nudm-uecm/v1`.

What it keeps while it runs: Valkey `contexts`, PostgreSQL `smsf.message_type`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address of the AMF | `amf_base_url` | `setting.amf_base_url` | test_li_smsf_e2e.cpp, test_service_traffic.cpp and 4 more |
| Address of the UDM | `udm_base_url` | `setting.udm_base_url` | test_amf_deregistration.cpp, test_smsf_udm_registration.cpp and 1 more |
| Network of this function | `plmn_id` | `setting.plmn_id` | **none** |
| Register at the UDM, so that SMS find their phone. Off only for tests | `udm_registration_enabled` | `setting.udm_registration_enabled` | test_amf_peer_uri_encoding.cpp, test_li_smsf_e2e.cpp and 4 more |
| Serve SMS also for a phone without SMS data in its subscription | `allow_without_sms_subscription_data` | `setting.allow_without_sms_subscription_data` | test_smsf_udm_registration.cpp |
| Charging of SMS: switched on or off, and whether it is charged before or after delivery | `sms_charging` | `sms_charging` | test_amf_sms_registration.cpp, test_li_smsf_e2e.cpp and 3 more |
| Facts for prices: what this function tells the CHF, so that a price can depend on it | `charging_facts` | `charging_facts` | test_sms_charging.cpp |
| SMS from phones: the causes that a phone is told when no message centre takes its SMS | `mo_sms` | `mo_sms`, `iwmsc` | test_sms_charging.cpp |
| SMS to phones: how long the phone has to answer, how many go out at a time, and from when on one counts as late | `mt_sms` | `mt_sms` | **none** |
| Interception point: switched on or off, and how the administration function reaches it | `li_poi` | `li_poi` | test_li_smsf_e2e.cpp, test_sms_charging.cpp and 3 more |
| Address of the function's database, with login | `database_url` | `setting.database_url` | test_smsc_e2e.cpp |
| SMS message types (operators edit it) | screen **Network data, SMS message types** | `smsf.message_type` | **none** |
| **MISSING:** Times of day for a message type, for example no advertising at night (operator's choice; no 3GPP rule) | to be made | smsf.message_type: more columns | to be made: an SMS of the type outside its time is refused or waits |

## SMS Router (`smsrouter`)

Specifications: TS 23.540, TS 29.577. Tests that use it: 3.

Interfaces named in its code (its own and those it calls): `nrouter-smservice/v1`.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Most SMS that wait for a phone at the same time | `max_sms_waiting` | `setting.max_sms_waiting` | **none** |
| How many seconds the SMSF may need for the phone's report; a little more than its own limit | `smsf_answer_seconds` | `setting.smsf_answer_seconds` | **none** |
| Most users with routing information here at the same time | `max_routes` | `setting.max_routes` | **none** |
| How many seconds the routing information of a user stays | `route_seconds` | `setting.route_seconds` | **none** |
| The fee for an SMS through this router, beside the charge for the SMS itself | `charging` | `setting.charging` | test_smsc_e2e.cpp |

## Party and customer management (`subscriber-management`)

Specifications: TMF632. Tests that use it: 8.

Interfaces named in its code (its own and those it calls): `internal-customer/v1`.

What it keeps while it runs: PostgreSQL `party.contact_medium`, PostgreSQL `party.credit_profile`, PostgreSQL `party.disability`, PostgreSQL `party.external_reference`, PostgreSQL `party.individual`, PostgreSQL `party.individual_identification`, PostgreSQL `party.language_ability`, PostgreSQL `party.organization`, PostgreSQL `party.organization_child_relationship`, PostgreSQL `party.organization_identification`, PostgreSQL `party.other_name_individual`, PostgreSQL `party.other_name_organization`, PostgreSQL `party.party_characteristic`, PostgreSQL `party.related_party`, PostgreSQL `party.skill`, PostgreSQL `party.tax_definition`, PostgreSQL `party.tax_exemption_certificate`, PostgreSQL `subscriber_mgmt.account`, PostgreSQL `subscriber_mgmt.product_subscription`, PostgreSQL `subscriber_mgmt.resource`, PostgreSQL `subscriber_mgmt.subscriber`, PostgreSQL `subscriber_mgmt.subscriber_lifecycle_event`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address of the function's database, with login | `database_url` | `setting.database_url` | test_customer_orders.cpp, test_seed_bundles.cpp |

## Trusted Non-3GPP Gateway Function (`tngf`)

Specifications: TS 23.501, TS 24.502. Tests that use it: 3.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Number of this gateway in the network | `tngf_id` | `setting.tngf_id` | **none** |
| Name of this gateway | `node_name` | `setting.node_name` | **none** |
| Country code of the network (three digits) | `mcc` | `setting.mcc` | node-config-cluster.py |
| Network code of the network (two or three digits) | `mnc` | `setting.mnc` | node-config-cluster.py |
| Addresses of the AMFs | `amf_hosts` | `amf_hosts` | **none** |
| Port of the AMF for N2 | `amf_port` | `setting.amf_port` | **none** |
| Seconds until a lost connection to the AMF is tried again | `amf_reconnect_seconds` | `setting.amf_reconnect_seconds` | **none** |
| Tracking areas and slices that the gateway offers | `supported_areas` | `supported_areas`, `slices` | **none** |
| Address at which phones connect; "auto" takes the one of the computer | `ike_address` | `setting.ike_address` | node-config-cluster.py |
| Name that the gateway shows to phones; "auto" takes its address | `ike_identity` | `setting.ike_identity` | **none** |
| Protection of the sign-in: the algorithms towards the phone, the preferred one first | `ike_algorithms` | `ike_algorithms`, `encryption`, `integrity` and 2 more | **none** |
| Encryption of user data: the algorithms towards the phone, the preferred one first | `esp_algorithms` | `esp_algorithms`, `esp_algorithms_encryption`, `esp_algorithms_integrity` | **none** |
| Tell each phone exactly which traffic belongs into its tunnel; off: all of it | `narrow_traffic_selectors` | `setting.narrow_traffic_selectors` | **none** |
| Use the protocol type of the specification in the tunnel to the phone; off: the one that common phones expect | `gre_protocol_type` | `setting.gre_protocol_type` | **none** |
| Address at which Wi-Fi access points connect | `radius_bind_address` | `setting.radius_bind_address` | **none** |
| Port at which Wi-Fi access points connect | `radius_port` | `setting.radius_port` | **none** |
| Trusted Wi-Fi access points: their addresses and the files with their RADIUS secrets | `access_points` | `access_points` | **none** |
| Network from which each phone gets an address for its signalling | `inner_network` | `setting.inner_network` | **none** |
| Name of the network interface for the signalling of the phones | `inner_interface` | `setting.inner_interface` | **none** |
| Port for the signalling of connected phones | `nas_tcp_port` | `setting.nas_tcp_port` | **none** |
| Address for user data towards the UPF; "auto" takes the one of the computer | `n3_address` | `setting.n3_address` | node-config-cluster.py |
| Memory for packets that wait to be read, in kilobytes | `receive_buffer_kilobytes` | `setting.receive_buffer_kilobytes` | **none** |
| Most phones at a time | `max_phones` | `setting.max_phones` | node-config-cluster.py |
| From this many half-open connections on, a phone must prove its address first, against floods | `cookie_threshold` | `setting.cookie_threshold` | **none** |
| Milliseconds until a message to a phone is repeated the first time | `retransmit_ms` | `setting.retransmit_ms` | **none** |
| How often a message to a phone is repeated | `retransmissions` | `setting.retransmissions` | **none** |
| Seconds that a phone has to finish its connection | `establishment_seconds` | `setting.establishment_seconds` | **none** |
| Seconds of silence after which the gateway checks whether a phone is still there | `liveness_seconds` | `setting.liveness_seconds` | **none** |

## Time Sensitive Communication and Time Synchronization Function (`tsctsf`)

Specifications: TS 23.501, TS 29.565. Tests that use it: 9.

Interfaces named in its code (its own and those it calls): `namf-evts/v1`, `nbsf-management/v1`, `nnrf-disc/v1`, `nnrf-nfm/v1`, `npcf-am-policyauthorization/v1`, `npcf-policyauthorization/v1`, `ntsctsf-asti/v1`, `ntsctsf-callback/v1`, `ntsctsf-qos-tscai/v1`, `nudm-sdm/v2`.

What it keeps while it runs: **nothing that survives a restart**.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| UDM to use (empty: the one the NRF names, N96) | `udm_base_url` | `setting.udm_base_url` | test_amf_deregistration.cpp, test_seal_quality.cpp |
| BSF to use (empty: the one the NRF names, N96) | `bsf_base_url` | `setting.bsf_base_url` | **none** |
| Network time over the radio for UEs that an application names (N89) | `time_distribution` | `time_distribution` | **none** |
| Facts for prices: what this function tells the CHF, so that a price can depend on it | `charging_facts` | `charging_facts` | **none** |

## UAS Application Enabler server (`uae`)

Specifications: TS 23.255, TS 29.257. Tests that use it: 4.

Interfaces named in its code (its own and those it calls): `uae-c2opmode-mngt/v1`, `uae-callback/v1`, `uae-daa/v1`, `uae-fpm/v1`, `uae-frs/v1`, `uae-ntz/v1`, `uae-uav-status/v1`, `uae-ucm/v1`, `uae-udi/v1`.

What it keeps while it runs: Valkey `c2`, Valkey `daa`, Valkey `drones`, Valkey `dynamic-info`, Valkey `flight-paths`, Valkey `flights`, Valkey `hosts`, Valkey `status`, Valkey `uavs`, Valkey `uss`, Valkey `zones`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| NEF that tells where the drones are | `nef_base_url` | `setting.nef_base_url` | **none** |
| Most subscriptions of each API | `max_subscriptions` | `setting.max_subscriptions` | **none** |
| Most drones in one subscription | `max_uavs_per_subscription` | `setting.max_uavs_per_subscription` | **none** |
| NF instance IDs that may use this server; empty: every one with a token | `consumers` | `consumers` | test_uae.cpp |
| GPSI of a drone by its CAA-level UAV ID | `uav_ids` | `uav_ids` | test_uae.cpp |
| Groups of drones: the phone identities (GPSI) of each | `uas_groups` | `uas_groups` | test_uae.cpp |
| Where the cells are: the coordinates of a drone in one | `cells` | `cells` | test_uae.cpp |
| Flight routes for drones | `flight_routes` | `flight_routes`, `closed_areas`, `coverage` | test_uae.cpp |
| A drone has arrived when it is this close to its goal, in metres | `arrival_range_metres` | `setting.arrival_range_metres` | **none** |
| Link that drones and their controllers register on (U1-AE) | `drone_link` | `drone_link` | test_uae.cpp |
| Messages with drones: the port, how long an answer may take, and how many go out at a time | `drone_messages` | `drone_messages` | test_uae.cpp |
| Charge the API calls of application functions at the CHF (N44) | `exposure_charging` | `exposure_charging`, `apis`, `charge` and 2 more | test_uae.cpp |
| Offer the northbound APIs through CAPIF | `capif` | `capif`, `capif_apis`, `resource_owner_apis` and 2 more | test_capif_nef.cpp |
| Facts for prices: what this function tells the CHF, so that a price can depend on it | `charging_facts` | `charging_facts` | test_uae.cpp |

## UE radio Capability Management Function (`ucmf`)

Specifications: TS 23.501, TS 29.673. Tests that use it: 2.

Interfaces named in its code (its own and those it calls): `nnrf-nfm/v1`, `nucmf-provisioning/v1`, `nucmf-uecm/v1`.

What it keeps while it runs: Valkey `dictionary`, Valkey `provisionings`, Valkey `subscriptions`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Version ID in the IDs this network gives out; another one makes all of them invalid (TS 23.501 5.9.10) | `version_id` | `setting.version_id` | test_radio_capability.cpp |
| Radio nodes give the capabilities for 4G and 5G (mode of operation A) | `both_formats_required` | `setting.both_formats_required` | **none** |
| Phone models that shall use their manufacturer's ID | `manufacturer_operation_tacs` | `manufacturer_operation_tacs` | test_radio_capability.cpp |
| Most entries in the dictionary, and most provisionings | `max_entries` | `setting.max_entries` | **none** |
| Most subscriptions of AMFs | `max_subscriptions` | `setting.max_subscriptions` | **none** |

## Unified Data Management (`udm`)

Specifications: TS 23.501, TS 29.503. Tests that use it: 114.

Interfaces named in its code (its own and those it calls): `namf-evts/v1`, `nipsmgw-smservice/v1`, `nnrf-nfm/v1`, `nrouter-smservice/v1`, `nsmf-event-exposure/v1`, `nudm-callback/v1`, `nudm-ee/v1`, `nudm-mt/v1`, `nudm-niddau/v1`, `nudm-pp/v1`, `nudm-rsds/v1`, `nudm-sdm/v2`, `nudm-ssau/v1`, `nudm-ueau/v1`, `nudm-uecm/v1`, `nudm-ueid/v1`, `nudr-dr/v2`.

What it keeps while it runs: Valkey `amf-non3gpp-registrations`, Valkey `amf-registrations`, Valkey `auth-events`, Valkey `ee-subscriptions`, Valkey `ip-sm-gw-registrations`, Valkey `nwdaf-registrations`, Valkey `pp-data`, Valkey `roaming-info-updates`, Valkey `sdm-subscriptions`, Valkey `shared-data-subscriptions`, Valkey `smf-registrations`, Valkey `smsf-3gpp-registrations`, Valkey `smsf-non3gpp-registrations`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address of the UDR | `udr_base_url` | `setting.udr_base_url` | test_customer_orders.cpp, test_nef_location.cpp and 6 more |
| SMFs that report the status of PDU sessions to the NEF (N29); empty: not offered | `smf_base_urls` | `smf_base_urls` | **none** |
| AMFs that report where a phone is to the NEF (N8); empty: not offered | `amf_base_urls` | `amf_base_urls` | test_amf_ngap_handover.cpp |
| Tell an AMF that a phone is no longer its own (N8) | `amf_deregistration_notice` | `amf_deregistration_notice` | **none** |
| Address of the 2G and 3G exchange that gets subscriber data; empty: none | `vlr_peer_address` | `setting.vlr_peer_address` | test_udm_map_insert_subscriber_data.cpp |
| Port of that exchange | `vlr_peer_port` | `setting.vlr_peer_port` | test_udm_map_insert_subscriber_data.cpp |
| Port for 2G and 3G networks that register a phone at the UDM; 0: none | `map_server_port` | `setting.map_server_port` | test_udm_map_server.cpp, test_udm_shutdown.cpp |
| Number (E.164) under which 2G and 3G networks reach the UDM | `hlr_number` | `setting.hlr_number` | test_udm_map_server.cpp |
| Interception point: switched on or off, and how the administration function reaches it | `li_poi` | `li_poi` | test_li_amf_e2e.cpp, test_li_nwdaf_e2e.cpp and 6 more |
| Realms whose phones log in at the AAA server of their own company (N83) | `aaa_realms` | `aaa_realms` | test_external_login.cpp |
| Concealed identity of phones (SUCI) | `suci` | `suci`, `keys` | test_udm_invalid_params.cpp, test_udm_mt_niddau_rsds_ssau_ueid.cpp |
| Identifiers of phones that are different for each application function | `af_identifiers` | `setting.af_identifiers` | test_nef_ue_identity.cpp |
| Own networks: a phone in any other network is roaming | `home_plmns` | `home_plmns` | test_nrf_other_networks.cpp, test_nrf_other_networks_rules.cpp |
| File with the keys that encrypt the SIM keys | `sim_key_file` | `setting.sim_key_file` | **none** |
| Who gets SMS through the SMS router, so that nobody learns where they are | `sms_routing` | `sms_routing`, `private_numbers` | test_smsc_e2e.cpp |
| **MISSING:** Own network code instead of the fixed 99970 (TS 29.503 plmn-id) | to be made | settings: home_plmns (exists) | to be made: a request without plmn-id gives the data of the set network |

## Unified Data Repository (`udr`)

Specifications: TS 23.501, TS 29.504. Tests that use it: 93.

Interfaces named in its code (its own and those it calls): `nnrf-nfm/v1`, `nudr-dr/v2`, `nudr-group-id-map/v1`, `oam-provisioning/v1`.

What it keeps while it runs: PostgreSQL `udr_5g_vn_group_pp_profile_data`, PostgreSQL `udr_5g_vn_groups`, PostgreSQL `udr_5mbs_data`, PostgreSQL `udr_a2x_data`, PostgreSQL `udr_aiot_af_authorization_data`, PostgreSQL `udr_aiot_device_profile_data`, PostgreSQL `udr_am_policy_data`, PostgreSQL `udr_amf_context`, PostgreSQL `udr_amf_non3gpp_context`, PostgreSQL `udr_authentication_status`, PostgreSQL `udr_authentication_subscription`, PostgreSQL `udr_bdt_data`, PostgreSQL `udr_cag_ack_data`, PostgreSQL `udr_coverage_restriction_data`, PostgreSQL `udr_data_restoration_subscriptions`, PostgreSQL `udr_ee_amf_subscription_info`, PostgreSQL `udr_ee_hss_subscription_info`, PostgreSQL `udr_ee_profile_data`, PostgreSQL `udr_ee_smf_subscription_info`, PostgreSQL `udr_ee_subscriptions`, PostgreSQL `udr_exposure_session_management_data`, PostgreSQL `udr_group_amf_subscription_info`, PostgreSQL `udr_group_control_data`, PostgreSQL `udr_group_ee_profile_data`, PostgreSQL `udr_group_ee_subscriptions`, PostgreSQL `udr_group_hss_subscription_info`, PostgreSQL `udr_group_identifiers`, PostgreSQL `udr_group_smf_subscription_info`, PostgreSQL `udr_identity_data`, PostgreSQL `udr_individual_authentication_status`, PostgreSQL `udr_ip_sm_gw_context`, PostgreSQL `udr_lcs_mo_data`, PostgreSQL `udr_lcs_privacy_data`, PostgreSQL `udr_lcs_subscription_data`, PostgreSQL `udr_location_data`, PostgreSQL `udr_mbs_group_membership`, PostgreSQL `udr_mbs_group_pp_profile_data`, PostgreSQL `udr_mbs_session_pol_data`, PostgreSQL `udr_mwd`, PostgreSQL `udr_nf_group_id_subscriptions`, PostgreSQL `udr_nf_group_ids`, PostgreSQL `udr_nidd_authorization_data`, PostgreSQL `udr_nidd_authorization_info`, PostgreSQL `udr_nssai_ack_data`, PostgreSQL `udr_odb_data`, PostgreSQL `udr_operator_specific_data`, PostgreSQL `udr_pdtq_data`, PostgreSQL `udr_pei_info`, PostgreSQL `udr_plmn_ue_policy_set`, PostgreSQL `udr_policy_data_subs_to_notify`, PostgreSQL `udr_policy_operator_specific_data`, PostgreSQL `udr_pp_data`, PostgreSQL `udr_pp_data_entry`, PostgreSQL `udr_pp_profile_data`, PostgreSQL `udr_prose_data`, PostgreSQL `udr_provisioned_data`, PostgreSQL `udr_ranging_slpos_data`, PostgreSQL `udr_rangingsl_privacy_data`, PostgreSQL `udr_roaming_information`, PostgreSQL `udr_routing_ids`, PostgreSQL `udr_sdm_hss_subscription_info`, PostgreSQL `udr_sdm_subscriptions`, PostgreSQL `udr_service_specific_auth_info`, PostgreSQL `udr_shared_data`, PostgreSQL `udr_slice_control_data`, PostgreSQL `udr_sm_policy_data`, PostgreSQL `udr_smf_registration`, PostgreSQL `udr_smsf_3gpp_context`, PostgreSQL `udr_smsf_non3gpp_context`, PostgreSQL `udr_sor_data`, PostgreSQL `udr_sponsor_connectivity_data`, PostgreSQL `udr_subs_to_notify`, PostgreSQL `udr_time_sync_data`, PostgreSQL `udr_traffic_influence_data`, PostgreSQL `udr_traffic_influence_sub`, PostgreSQL `udr_uc_data`, PostgreSQL `udr_ue_policy_set`, PostgreSQL `udr_upu_data`, PostgreSQL `udr_usage_mon_data`, PostgreSQL `udr_v2x_data`, PostgreSQL `udr.location_privacy`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Address of the database with the business tables that operators edit for this function | `functions_database_url` | `setting.functions_database_url` | test_location_e2e.cpp |
| Address of the function's database, with login | `database_url` | `setting.database_url` | test_node_config.cpp, test_drone_authentication.cpp and 7 more |
| Start with test subscribers. Never in a network with customers | `test_data` | `setting.test_data` | test_udr_oam_provisioning.cpp |
| Certificates that may create subscribers in the UDR | `oam_provisioning_allowed_clients` | `oam_provisioning_allowed_clients` | **none** |
| File with the keys that encrypt the SIM keys | `sim_key_file` | `setting.sim_key_file` | **none** |
| Who may locate a subscriber (operators edit it) | screen **Network data, Who may locate a subscriber** | `udr.location_privacy` | test_location_e2e.cpp |

## Unstructured Data Storage Function (`udsf`)

Specifications: TS 23.501, TS 29.598. Tests that use it: 6.

Interfaces named in its code (its own and those it calls): `nnrf-nfm/v1`, `nudsf-dr/v1`, `nudsf-timer/v1`.

What it keeps while it runs: Valkey, under its own keys.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Seconds between two signs of life to the NRF | `nrf_heartbeat_seconds` | `setting.nrf_heartbeat_seconds` | **none** |
| Realms and the storages in each | `storages` | `storages` | test_udsf.cpp |
| Milliseconds between two looks for records that have expired | `expiry_sweep_interval_ms` | `setting.expiry_sweep_interval_ms` | test_udsf.cpp |
| Longest life of a record in seconds; 0: no limit | `max_record_ttl_seconds` | `setting.max_record_ttl_seconds` | **none** |
| Longest life of a subscription, in seconds | `max_subscription_seconds` | `setting.max_subscription_seconds` | test_udsf.cpp |
| Seconds for which another function may keep a record that it has read | `cache_max_age_seconds` | `setting.cache_max_age_seconds` | **none** |

## User Plane Function (`upf`)

Specifications: TS 23.501, TS 29.244. Tests that use it: 72.

Interfaces named in its code (its own and those it calls): `nnrf-nfm/v1`, `nupf-ee/v1`, `nupf-gueip/v1`.

What it keeps while it runs: Valkey `event-subscriptions`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| Port for N4 | `pfcp_bind_port` | `setting.pfcp_bind_port` | test_i_smf.cpp, test_nrf_other_networks.cpp |
| Address for N4 | `pfcp_bind_address` | `setting.pfcp_bind_address` | node-config-cluster.py |
| Fixed NF instance ID (UUID) that prices per UPF name; empty: a new one at each start | `nf_instance_id` | `setting.nf_instance_id` | **none** |
| Order in the SMF's choice, the lowest first | `priority` | `setting.priority` | test_amf_ngap_handover.cpp, test_smf_upf_pool.cpp and 1 more |
| Slices and data networks this UPF serves (none: any) | `served_slices` | `served_slices`, `dnns`, `dnais` | **none** |
| Tracking areas this UPF serves (none: all; needs served_slices) | `served_tais` | `served_tais` | **none** |
| Whether a usage report counts from the start of the session ("cumulative") or since the last report. SMF and UPF must have the same, and the CHF must fit it | `usage_reporting_mode` | `setting.usage_reporting_mode` | **none** |
| N6: towards the data network (MTU, UE address pools routed to it) | `n6` | `n6`, `ue_pools` | test_upf_n6_config.cpp, test_vn_groups.cpp |
| N3: address of this host to receive on; empty: the advertised one. They differ behind address translation | `n3_bind_address` | `setting.n3_bind_address` | test_upf_n6_config.cpp |
| N3: receive buffer for uplink packets, in kilobytes; what does not fit is lost | `n3_receive_buffer_kilobytes` | `setting.n3_receive_buffer_kilobytes` | test_upf_n6_config.cpp |
| N4: seconds before a usage report without an answer is sent again | `report_retry_seconds` | `setting.report_retry_seconds` | **none** |
| N4: how often a usage report is sent again | `report_retries` | `setting.report_retries` | **none** |
| Downlink packets kept for idle phones, and when the SMF is told again (0: once) | `dl_buffering` | `setting.dl_buffering` | test_upf_idle_datapath.cpp, test_upf_n6_config.cpp |
| N19: most members of 5G VN groups at other UPFs (0: this UPF serves no groups) | `vn_max_remote_members` | `setting.vn_max_remote_members` | **none** |
| Broadcast and multicast data (N4mb, N3mb, N6mb) | `mbs` | `setting.mbs` | **none** |
| Interception point: switched on or off, and how the administration function reaches it | `li_poi` | `li_poi` | test_li_amf_e2e.cpp, test_li_udm_e2e.cpp |

## V2X Application Enabler server (`vae`)

Specifications: TS 23.286, TS 29.486. Tests that use it: 3.

Interfaces named in its code (its own and those it calls): `vae-app-req/v1`, `vae-callback/v1`, `vae-dynamic-group/v1`, `vae-hdmap-dynamic-info/v1`, `vae-message-delivery/v1`, `vae-pc5-prov-req/v1`, `vae-service-continuity/v1`, `vae-session-Oriented-service/v1`, `vae-sqci/v1`, `vae-v2P-app-req/v1`, `vae-v2v-config-req/v1`.

What it keeps while it runs: Valkey `nearby`, Valkey `ues`, Valkey `vehicles`.

| Capability | Setting | Tables | Tests |
|---|---|---|---|
| NEF that tells where the vehicles are | `nef_base_url` | `setting.nef_base_url` | **none** |
| Most subscriptions | `max_subscriptions` | `setting.max_subscriptions` | **none** |
| NF instance IDs that may use this server; empty: every one with a token | `consumers` | `consumers` | test_vae.cpp |
| V2X UEs: the GPSI of each by its V2X UE ID | `v2x_ues` | `v2x_ues` | test_vae.cpp |
| V2X services offered in each area, by its GEO ID | `service_areas` | `service_areas` | test_vae.cpp |
| Where the cells are: the coordinates of a vehicle in one | `cells` | `cells` | test_vae.cpp |
| Groups of vehicles: the members of each | `v2x_groups` | `v2x_groups` | **none** |
| IP address of the server of each V2X service | `v2x_service_addresses` | `v2x_service_addresses` | test_vae.cpp |
| Link to vehicles: switched on or off, and where the vehicles connect | `vehicle_link` | `vehicle_link` | test_vae.cpp |
| Messages to vehicles: the port, how long an answer may take, and how many go out at a time | `vehicle_messages` | `setting.vehicle_messages` | test_vae.cpp |
| Vehicle groups on the direct radio link: the range of numbers that groups get | `layer2_groups` | `setting.layer2_groups` | test_vae.cpp |
| Direct radio between vehicles (PC5), by V2X service | `pc5_parameters` | `pc5_parameters`, `plmns`, `layer2_ids` and 2 more | test_vae.cpp |
| Quality for vehicles: which quality of the PCF belongs to HIGH, MEDIUM and LOW | `service_levels` | `setting.service_levels` | test_vae.cpp |
| Seconds within which quality for a vehicle must be there | `qos_allocation_seconds` | `setting.qos_allocation_seconds` | test_vae.cpp |
| Automation of driving: the level that is reported with and without guaranteed quality | `levels_of_automation` | `setting.levels_of_automation` | **none** |
| Charge the API calls of application functions at the CHF (N44) | `exposure_charging` | `exposure_charging`, `apis`, `charge` and 2 more | test_vae.cpp |
| Offer the northbound APIs through CAPIF | `capif` | `capif`, `capif_apis`, `resource_owner_apis` and 2 more | test_capif_nef.cpp |
| Facts for prices: what this function tells the CHF, so that a price can depend on it | `charging_facts` | `charging_facts` | test_vae.cpp |
