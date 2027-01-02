-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA nef;
CREATE TABLE nef.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    redis_user text,
    redis_password_file text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    advertised_ipv4 text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    told_parameters_set boolean NOT NULL DEFAULT false,
    scp_base_url text,
    sbi_alternatives_set boolean NOT NULL DEFAULT false,
    self_base_url text NOT NULL,
    udr_base_url text NOT NULL,
    pcf_base_url text NOT NULL,
    background_data_at_pcf boolean NOT NULL,
    vn_groups_at_udm boolean NOT NULL,
    bsf_base_url text,
    udm_base_url text NOT NULL,
    aanf_base_url text,
    nsacf_base_url text,
    hss_base_url text NOT NULL,
    ucmf_base_url text,
    nwdaf_base_url text,
    analytics_exposure_set boolean NOT NULL DEFAULT false,
    af_services_set boolean NOT NULL DEFAULT false,
    amf_base_urls_set boolean NOT NULL DEFAULT false,
    application_functions_set boolean NOT NULL DEFAULT false,
    ue_identity_callers_set boolean NOT NULL DEFAULT false,
    location_consent_set boolean NOT NULL DEFAULT false,
    signed_location_reports_set boolean NOT NULL DEFAULT false,
    signed_location_reports_enabled boolean,
    signed_location_reports_issuer text,
    signed_location_reports_private_key_file text,
    exposure_charging_set boolean NOT NULL DEFAULT false,
    li_poi_set boolean NOT NULL DEFAULT false,
    ambient_iot_set boolean NOT NULL DEFAULT false,
    tsctsf_base_url text,
    oauth2_required boolean,
    store_max_entries bigint NOT NULL,
    store_max_entries_per_consumer bigint NOT NULL,
    subscription_max_lifetime_seconds bigint NOT NULL,
    redis_url text,
    redis_mode text CHECK (redis_mode IN ('single', 'cluster')),
    redis_pool_size bigint,
    state_name text,
    store_sweep_interval_seconds bigint NOT NULL,
    group_message_bit_rate text NOT NULL,
    group_message_max_octets bigint NOT NULL,
    group_message_repeat_seconds bigint NOT NULL,
    uss_base_urls_set boolean NOT NULL DEFAULT false,
    uss_default_base_url text,
    uss_certificate_names_set boolean NOT NULL DEFAULT false,
    uss_response_timeout_ms bigint,
    capif_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE nef.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nef.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nef.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.analytics_exposure (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.setting(id) ON DELETE CASCADE,
    hide_dnn_and_slice boolean,
    hide_network_area boolean,
    network_area_consumers_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nef.network_area_consumers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.analytics_exposure(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.af_services (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    sst bigint NOT NULL,
    sd text,
    UNIQUE (parent_id, key)
);
CREATE TABLE nef.amf_base_urls (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.application_functions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE nef.value (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.application_functions(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.ue_identity_callers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.location_consent (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.setting(id) ON DELETE CASCADE,
    required boolean,
    edge_servers_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nef.edge_servers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.location_consent(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.exposure_charging (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.setting(id) ON DELETE CASCADE,
    enabled boolean,
    chf_base_url text,
    mode text CHECK (mode IN ('PEC', 'IEC')),
    no_answer text CHECK (no_answer IN ('reject', 'allow')),
    rating_group bigint,
    apis_set boolean NOT NULL DEFAULT false,
    charge_set boolean NOT NULL DEFAULT false,
    only_results_set boolean NOT NULL DEFAULT false,
    timeout_ms bigint,
    retry_interval_ms bigint,
    workers bigint,
    max_queued bigint,
    rating_groups_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nef.apis (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.exposure_charging(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.charge (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.exposure_charging(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('INVOCATION', 'NOTIFICATION')),
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.only_results (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.exposure_charging(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.rating_groups (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.exposure_charging(id) ON DELETE CASCADE,
    key text NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE nef.li_poi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.setting(id) ON DELETE CASCADE,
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
CREATE TABLE nef.ambient_iot (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.setting(id) ON DELETE CASCADE,
    aiotfs_set boolean NOT NULL DEFAULT false,
    external_areas_set boolean NOT NULL DEFAULT false,
    max_operations bigint,
    max_duration_seconds bigint,
    UNIQUE (parent_id)
);
CREATE TABLE nef.aiotfs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.ambient_iot(id) ON DELETE CASCADE,
    position integer NOT NULL,
    base_url text NOT NULL,
    areas_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.areas (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.aiotfs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    aiot_area_code text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.external_areas (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.ambient_iot(id) ON DELETE CASCADE,
    key text NOT NULL,
    value_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE nef.external_areas_value (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.external_areas(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    aiot_area_code text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.uss_base_urls (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE nef.uss_certificate_names (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE nef.capif (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.setting(id) ON DELETE CASCADE,
    enabled boolean,
    ccf_base_url text,
    credential_file text,
    state_dir text,
    ccf_ca_cert_file text,
    trust_bundle text,
    token_public_key text,
    callback_base_url text,
    api_host text,
    api_port bigint,
    apis_set boolean NOT NULL DEFAULT false,
    resource_owner_apis_set boolean NOT NULL DEFAULT false,
    categories_set boolean NOT NULL DEFAULT false,
    shareable boolean,
    share_with_set boolean NOT NULL DEFAULT false,
    refresh_seconds bigint,
    log_interval_ms bigint,
    max_logs bigint,
    UNIQUE (parent_id)
);
CREATE TABLE nef.capif_apis (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.capif(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.resource_owner_apis (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.capif(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nef.categories (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.capif(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE nef.share_with (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nef.capif(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
