-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA amf;
CREATE TABLE amf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    redis_user text,
    redis_password_file text,
    port bigint NOT NULL,
    advertised_ipv4 text NOT NULL,
    self_base_url text,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    told_parameters_set boolean NOT NULL DEFAULT false,
    scp_base_url text,
    sbi_alternatives_set boolean NOT NULL DEFAULT false,
    ausf_base_url text NOT NULL,
    pcf_base_url text NOT NULL,
    smf_base_url text NOT NULL,
    smf_selection text CHECK (smf_selection IN ('configured', 'nrf')),
    nssf_base_url text NOT NULL,
    amf_name text,
    nssf_slices_set boolean NOT NULL DEFAULT false,
    nssf_slices_report_availability boolean,
    nssf_slices_refresh_seconds bigint,
    nssf_slices_ask_at_registration boolean,
    udm_base_url text NOT NULL,
    slice_admission text CHECK (slice_admission IN ('subscription', 'all')),
    default_dnn text,
    keep_ue_contexts boolean,
    state_name text,
    supported_slices_set boolean NOT NULL DEFAULT false,
    nsacf_base_url text NOT NULL,
    smsf_base_url text NOT NULL,
    nssaaf_base_url text NOT NULL,
    slice_authentication_set boolean NOT NULL DEFAULT false,
    nef_base_url text NOT NULL,
    uas_set boolean NOT NULL DEFAULT false,
    aiot_max_sessions bigint NOT NULL,
    broadcast_first_answer_ms bigint NOT NULL,
    broadcast_max_sessions bigint NOT NULL,
    ucmf_base_url text NOT NULL,
    radio_capability_ids_set boolean NOT NULL DEFAULT false,
    radio_capability_ids_enabled boolean,
    radio_capability_ids_id_to_gnb boolean,
    radio_capability_ids_timeout_ms bigint,
    radio_capability_ids_max_cached bigint,
    eir_base_url text NOT NULL,
    equipment_check_set boolean NOT NULL DEFAULT false,
    equipment_check_enabled boolean,
    equipment_check_unknown_equipment text CHECK (equipment_check_unknown_equipment IN ('allow', 'reject')),
    equipment_check_no_answer text CHECK (equipment_check_no_answer IN ('allow', 'reject')),
    udm_registration_set boolean NOT NULL DEFAULT false,
    udm_registration_enabled boolean,
    udm_registration_no_answer text CHECK (udm_registration_no_answer IN ('allow', 'reject')),
    udm_registration_timeout_ms bigint,
    udm_registration_t3522_ms bigint,
    reachability_set boolean NOT NULL DEFAULT false,
    context_backup_set boolean NOT NULL DEFAULT false,
    context_transfer_set boolean NOT NULL DEFAULT false,
    context_transfer_enabled boolean,
    context_transfer_timeout_ms bigint,
    registration_charging_set boolean NOT NULL DEFAULT false,
    redis_url text NOT NULL,
    redis_mode text,
    redis_pool_size bigint,
    ngap_bind_address text NOT NULL,
    ngap_bind_port bigint NOT NULL,
    ngap_workers bigint,
    handover_set boolean NOT NULL DEFAULT false,
    handover_source_release_milliseconds bigint,
    amf_region_id bigint NOT NULL,
    amf_set_id bigint NOT NULL,
    amf_pointer bigint NOT NULL,
    ims_voice_over_ps_3gpp boolean,
    li_poi_set boolean NOT NULL DEFAULT false,
    nas_security_set boolean NOT NULL DEFAULT false,
    n26_set boolean NOT NULL DEFAULT false,
    oauth2_required boolean,
    management_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE amf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE amf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE amf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.supported_slices (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint NOT NULL,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.slice_authentication (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    t3575_ms bigint,
    t3555_ms bigint,
    timeout_ms bigint,
    retry_seconds bigint,
    UNIQUE (parent_id)
);
CREATE TABLE amf.uas (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    services_set boolean NOT NULL DEFAULT false,
    timeout_ms bigint,
    on_failure text CHECK (on_failure IN ('keep_registered', 'deregister')),
    ue_answer_ms bigint,
    t3555_ms bigint,
    retry_seconds bigint,
    UNIQUE (parent_id)
);
CREATE TABLE amf.services (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.uas(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnn text NOT NULL,
    snssai_set boolean NOT NULL DEFAULT false,
    snssai_sst bigint,
    snssai_sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.reachability (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    t3512_s bigint,
    mobile_reachable_extra_s bigint,
    implicit_deregistration_s bigint,
    non_3gpp_implicit_deregistration_s bigint,
    UNIQUE (parent_id)
);
CREATE TABLE amf.context_backup (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    enabled boolean NOT NULL,
    udsf_base_url text,
    realm_id text,
    storage_id text,
    kek_file text,
    ttl_seconds bigint,
    timeout_ms bigint,
    UNIQUE (parent_id)
);
CREATE TABLE amf.registration_charging (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    chf_base_url text,
    home_chf_base_urls_set boolean NOT NULL DEFAULT false,
    charge_set boolean NOT NULL DEFAULT false,
    timeout_ms bigint,
    retry_interval_ms bigint,
    workers bigint,
    max_queued bigint,
    UNIQUE (parent_id)
);
CREATE TABLE amf.home_chf_base_urls (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.registration_charging(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE amf.charge (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.registration_charging(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('INITIAL', 'MOBILITY', 'PERIODIC', 'DEREGISTRATION')),
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.li_poi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    x1_bind_address text,
    x1_port bigint,
    ne_identifier text,
    network_function_id text,
    interception_point_id text,
    mdf2_host text,
    mdf2_port bigint,
    mdf2_sni text,
    x1_keepalive_p1_seconds bigint,
    x1_keepalive_p2_seconds bigint,
    x1_keepalive_p3_seconds bigint,
    x1_allow_deactivate_all boolean,
    UNIQUE (parent_id)
);
CREATE TABLE amf.nas_security (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    ciphering_priority_set boolean NOT NULL DEFAULT false,
    integrity_priority_set boolean NOT NULL DEFAULT false,
    alg_providers_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE amf.ciphering_priority (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.nas_security(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NEA0', '128-NEA1', '128-NEA2')),
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.integrity_priority (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.nas_security(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('128-NIA1', '128-NIA2')),
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.alg_providers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.nas_security(id) ON DELETE CASCADE,
    position integer NOT NULL,
    path text NOT NULL,
    sha256 text NOT NULL,
    vectors text,
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.n26 (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    bind_address text,
    port bigint,
    advertised_ipv4 text,
    t3_response_ms bigint,
    n3_requests bigint,
    mmes_set boolean NOT NULL DEFAULT false,
    ciphering_priority_set boolean NOT NULL DEFAULT false,
    integrity_priority_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE amf.mmes (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.n26(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mme_group_id bigint NOT NULL,
    mme_code bigint NOT NULL,
    ipv4 text NOT NULL,
    port bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.n26_ciphering_priority (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.n26(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('128-EEA1', '128-EEA2')),
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.n26_integrity_priority (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.n26(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('128-EIA1', '128-EIA2')),
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.management (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    function_dn text,
    manager_certificate_names_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE amf.manager_certificate_names (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.management(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
