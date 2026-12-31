-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA aiotf;
CREATE TABLE aiotf.setting (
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
    adm_base_url text NOT NULL,
    self_base_url text NOT NULL,
    af_authorization boolean NOT NULL,
    cipher_commands boolean NOT NULL,
    min_time_interval_seconds bigint NOT NULL,
    session_timeout_seconds bigint NOT NULL,
    max_operations bigint NOT NULL,
    max_named_devices bigint NOT NULL,
    workers bigint NOT NULL,
    redis_url text,
    redis_mode text,
    redis_pool_size bigint,
    state_name text,
    ng_ran_nodes_set boolean NOT NULL DEFAULT false,
    oauth2_required boolean NOT NULL,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE aiotf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aiotf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE aiotf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aiotf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE aiotf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aiotf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE aiotf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aiotf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE aiotf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aiotf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE aiotf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aiotf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE aiotf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aiotf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE aiotf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aiotf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE aiotf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aiotf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE aiotf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aiotf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE aiotf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aiotf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE aiotf.ng_ran_nodes (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aiotf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    ran_node_id_set boolean NOT NULL DEFAULT false,
    amf_base_url text NOT NULL,
    areas_set boolean NOT NULL DEFAULT false,
    readers_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE aiotf.ran_node_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aiotf.ng_ran_nodes(id) ON DELETE CASCADE,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    g_nb_id_set boolean NOT NULL DEFAULT false,
    g_nb_id_bit_length bigint,
    g_nb_id_gnb_value text,
    UNIQUE (parent_id)
);
CREATE TABLE aiotf.areas (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aiotf.ng_ran_nodes(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    aiot_area_code text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE aiotf.readers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aiotf.ng_ran_nodes(id) ON DELETE CASCADE,
    position integer NOT NULL,
    index bigint NOT NULL,
    areas_set boolean NOT NULL DEFAULT false,
    location_set boolean NOT NULL DEFAULT false,
    location_custom_loc_info text,
    UNIQUE (parent_id, position)
);
CREATE TABLE aiotf.readers_areas (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aiotf.readers(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    aiot_area_code text NOT NULL,
    UNIQUE (parent_id, position)
);
