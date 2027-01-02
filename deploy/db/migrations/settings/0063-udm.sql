-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA udm;
CREATE TABLE udm.setting (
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
    udr_base_url text NOT NULL,
    self_base_url text NOT NULL,
    smf_base_urls_set boolean NOT NULL DEFAULT false,
    amf_base_urls_set boolean NOT NULL DEFAULT false,
    amf_deregistration_notice_set boolean NOT NULL DEFAULT false,
    vlr_peer_address text NOT NULL,
    vlr_peer_port bigint NOT NULL,
    map_server_port bigint NOT NULL,
    hlr_number text NOT NULL,
    li_poi_set boolean NOT NULL DEFAULT false,
    aaa_realms_set boolean NOT NULL DEFAULT false,
    suci_set boolean NOT NULL DEFAULT false,
    af_identifiers_set boolean NOT NULL DEFAULT false,
    af_identifiers_realm text,
    af_identifiers_key_file text,
    home_plmns_set boolean NOT NULL DEFAULT false,
    sim_key_file text,
    redis_url text,
    redis_mode text CHECK (redis_mode IN ('single', 'cluster')),
    redis_pool_size bigint,
    state_name text,
    oauth2_required boolean,
    store_max_entries bigint NOT NULL,
    store_max_entries_per_consumer bigint NOT NULL,
    subscription_max_lifetime_seconds bigint NOT NULL,
    store_sweep_interval_seconds bigint NOT NULL,
    sms_routing_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE udm.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udm.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE udm.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udm.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE udm.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udm.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE udm.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udm.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE udm.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udm.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE udm.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udm.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE udm.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udm.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE udm.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udm.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE udm.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udm.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE udm.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udm.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE udm.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udm.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE udm.smf_base_urls (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udm.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE udm.amf_base_urls (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udm.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE udm.amf_deregistration_notice (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udm.setting(id) ON DELETE CASCADE,
    enabled boolean,
    timeout_ms bigint,
    retry_interval_ms bigint,
    attempts bigint,
    workers bigint,
    max_queued bigint,
    UNIQUE (parent_id)
);
CREATE TABLE udm.li_poi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udm.setting(id) ON DELETE CASCADE,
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
CREATE TABLE udm.aaa_realms (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udm.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE udm.suci (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udm.setting(id) ON DELETE CASCADE,
    accept_null_scheme boolean,
    keys_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE udm.keys (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udm.suci(id) ON DELETE CASCADE,
    position integer NOT NULL,
    id_ bigint NOT NULL,
    profile text NOT NULL CHECK (profile IN ('A', 'B')),
    private_key_file text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE udm.home_plmns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udm.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE udm.sms_routing (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udm.setting(id) ON DELETE CASCADE,
    router text NOT NULL CHECK (router IN ('NOBODY', 'LISTED', 'EVERYBODY')),
    private_numbers_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE udm.private_numbers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udm.sms_routing(id) ON DELETE CASCADE,
    position integer NOT NULL,
    first text NOT NULL,
    last text NOT NULL,
    UNIQUE (parent_id, position)
);
