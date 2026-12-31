-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA common;
CREATE TABLE common.node (
    node text PRIMARY KEY,
    component text NOT NULL,
    version bigint NOT NULL,
    changed_by text NOT NULL,
    changed_at_ms bigint NOT NULL,
    delivered_sha256 text NOT NULL -- of the sealed document in etcd that these rows are
);
-- The settings that an operator changed. Their values are in the tables of the function.
CREATE TABLE common.operator_change (
    node text NOT NULL REFERENCES common.node(node) ON DELETE CASCADE,
    path text NOT NULL, -- a JSON pointer
    PRIMARY KEY (node, path)
);
CREATE TABLE common.history (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL,
    version bigint NOT NULL,
    at timestamptz NOT NULL DEFAULT now(),
    changed_by text NOT NULL,
    reason text NOT NULL CHECK (reason IN ('operator', 'program')) -- program: a release brought other settings
);
CREATE INDEX history_node ON common.history (node, id);
CREATE TABLE common.history_change (
    history_id bigint NOT NULL REFERENCES common.history(id) ON DELETE CASCADE,
    path text NOT NULL,
    old_value text, -- JSON; NULL: the setting was not there. Sealed when it is a secret
    new_value text,
    PRIMARY KEY (history_id, path)
);

CREATE SCHEMA aanf;
CREATE TABLE aanf.setting (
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
    redis_url text NOT NULL,
    kaf_lifetime_seconds bigint NOT NULL,
    supi_to_af_without_token boolean,
    allowed_af_fqdns_set boolean NOT NULL DEFAULT false,
    udm_base_url text,
    gpsi_af_fqdns_set boolean NOT NULL DEFAULT false,
    self_base_url text,
    deny_roaming_ues boolean,
    roaming_check_on_udm_failure text,
    oauth2_required boolean,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE aanf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aanf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE aanf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aanf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE aanf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aanf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE aanf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aanf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE aanf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aanf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE aanf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aanf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE aanf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aanf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE aanf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aanf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE aanf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aanf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE aanf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aanf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE aanf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aanf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE aanf.allowed_af_fqdns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aanf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE aanf.gpsi_af_fqdns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES aanf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA adm;
CREATE TABLE adm.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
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
    device_keys_file text NOT NULL,
    max_authentication_vectors bigint NOT NULL,
    oauth2_required boolean NOT NULL,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE adm.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adm.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE adm.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adm.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE adm.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adm.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE adm.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adm.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE adm.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adm.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE adm.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adm.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE adm.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adm.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE adm.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adm.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE adm.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adm.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE adm.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adm.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE adm.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adm.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA adrf;
CREATE TABLE adrf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    redis_user text,
    redis_password_file text,
    port bigint NOT NULL,
    advertised_ipv4 text NOT NULL,
    self_base_url text NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    told_parameters_set boolean NOT NULL DEFAULT false,
    scp_base_url text,
    sbi_alternatives_set boolean NOT NULL DEFAULT false,
    redis_url text NOT NULL,
    nrf_heartbeat_seconds bigint NOT NULL,
    dccf_base_url text NOT NULL,
    nwdaf_base_url text NOT NULL,
    data_store_set boolean NOT NULL DEFAULT false,
    ml_model_store_database_url text NOT NULL,
    storage_policy_set boolean NOT NULL DEFAULT false,
    retrieval_set boolean NOT NULL DEFAULT false,
    retrieval_fetch_buffer_ttl_seconds bigint,
    retrieval_sweep_interval_seconds bigint,
    ml_model_access_policy text NOT NULL,
    ml_model_download_max_bytes bigint NOT NULL,
    oauth2_required boolean,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE adrf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adrf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE adrf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adrf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE adrf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adrf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE adrf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adrf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE adrf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adrf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE adrf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adrf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE adrf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adrf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE adrf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adrf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE adrf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adrf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE adrf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adrf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE adrf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adrf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE adrf.data_store (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adrf.setting(id) ON DELETE CASCADE,
    host text,
    port bigint,
    user_ text,
    password text,
    database text,
    max_rows bigint,
    UNIQUE (parent_id)
);
CREATE TABLE adrf.storage_policy (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES adrf.setting(id) ON DELETE CASCADE,
    default_lifetime_seconds bigint,
    max_lifetime_seconds bigint,
    alert_lead_seconds bigint,
    alert_grace_seconds bigint,
    reaper_interval_seconds bigint,
    UNIQUE (parent_id)
);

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

CREATE SCHEMA akma_af;
CREATE TABLE akma_af.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    advertised_ipv4 text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    told_parameters_set boolean NOT NULL DEFAULT false,
    aanf_base_url text NOT NULL,
    gba_bsf_base_url text NOT NULL,
    push_port bigint NOT NULL,
    push_callers_set boolean NOT NULL DEFAULT false,
    push_key_seconds bigint NOT NULL,
    balance_management_base_url text NOT NULL,
    fqdn text NOT NULL,
    realm_prefix text NOT NULL CHECK (realm_prefix IN ('3GPP-bootstrapping-akma', '3gpp-akma')),
    context_seconds bigint NOT NULL,
    nonce_seconds bigint NOT NULL,
    timeout_ms bigint NOT NULL,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE akma_af.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES akma_af.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE akma_af.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES akma_af.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE akma_af.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES akma_af.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE akma_af.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES akma_af.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE akma_af.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES akma_af.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE akma_af.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES akma_af.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE akma_af.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES akma_af.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE akma_af.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES akma_af.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE akma_af.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES akma_af.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE akma_af.push_callers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES akma_af.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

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

CREATE SCHEMA ausf;
CREATE TABLE ausf.setting (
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
    udm_base_url text NOT NULL,
    nssaaf_base_url text,
    redis_url text NOT NULL,
    akma_set boolean NOT NULL DEFAULT false,
    akma_aanf_base_url text,
    akma_home_mcc text,
    akma_home_mnc text,
    oauth2_required boolean,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE ausf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ausf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE ausf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ausf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE ausf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ausf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ausf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ausf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE ausf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ausf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE ausf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ausf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ausf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ausf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ausf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ausf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE ausf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ausf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE ausf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ausf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE ausf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ausf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA balance_management;
CREATE TABLE balance_management.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    db_pool_size bigint NOT NULL,
    metrics_bind_address text NOT NULL,
    self_base_url text NOT NULL,
    database_url text NOT NULL,
    max_tps numeric,
    tps_burst numeric
);

CREATE SCHEMA bsf;
CREATE TABLE bsf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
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
    self_base_url text,
    oauth2_required boolean,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE bsf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES bsf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE bsf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES bsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE bsf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES bsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE bsf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES bsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE bsf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES bsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE bsf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES bsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE bsf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES bsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE bsf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES bsf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE bsf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES bsf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE bsf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES bsf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE bsf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES bsf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA capif;
CREATE TABLE capif.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    redis_user text,
    redis_password_file text,
    port bigint NOT NULL,
    onboarding_port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    api_root text NOT NULL,
    onboarding_api_root text NOT NULL,
    ccf_id text NOT NULL,
    redis_url text NOT NULL,
    trust_bundle_path text NOT NULL,
    ccf_ca_cert_path text NOT NULL,
    ccf_ca_key_path text NOT NULL,
    regsec_kek_file text NOT NULL,
    credential_issuers_set boolean NOT NULL DEFAULT false,
    issued_cert_validity_hours bigint NOT NULL,
    token_private_key_path text NOT NULL,
    token_validity_seconds bigint NOT NULL,
    supported_security_methods_set boolean NOT NULL DEFAULT false,
    max_provider_domains bigint,
    max_api_invokers bigint,
    max_service_apis bigint,
    max_event_subscriptions bigint,
    max_invocation_logs bigint,
    resource_owner_functions_set boolean NOT NULL DEFAULT false,
    operators_set boolean NOT NULL DEFAULT false,
    peers_set boolean NOT NULL DEFAULT false,
    access_control_policies_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE capif.credential_issuers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES capif.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    iss text,
    public_key_path text,
    UNIQUE (parent_id, position)
);
CREATE TABLE capif.supported_security_methods (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES capif.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE capif.resource_owner_functions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES capif.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE capif.operators (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES capif.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE capif.peers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES capif.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    ccf_id text NOT NULL,
    base_url text NOT NULL,
    certificate_cn text NOT NULL,
    provider_domain text NOT NULL,
    same_provider boolean NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE capif.access_control_policies (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES capif.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_name text,
    api_invoker_id text,
    allowed_invocations_per_second bigint,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA cbcf;
CREATE TABLE cbcf.setting (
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
    redis_url text,
    redis_mode text CHECK (redis_mode IN ('single', 'cluster')),
    redis_pool_size bigint,
    state_name text,
    cbe_names_set boolean NOT NULL DEFAULT false,
    amf_refresh_seconds bigint NOT NULL,
    amf_retry_seconds bigint NOT NULL,
    max_warnings bigint NOT NULL,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE cbcf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES cbcf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE cbcf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES cbcf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE cbcf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES cbcf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE cbcf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES cbcf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE cbcf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES cbcf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE cbcf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES cbcf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE cbcf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES cbcf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE cbcf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES cbcf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE cbcf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES cbcf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE cbcf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES cbcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE cbcf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES cbcf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE cbcf.cbe_names (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES cbcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA chf;
CREATE TABLE chf.setting (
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
    home_plmns_set boolean NOT NULL DEFAULT false,
    visited_networks_set boolean NOT NULL DEFAULT false,
    sepp_certificate_names_set boolean NOT NULL DEFAULT false,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    told_parameters_set boolean NOT NULL DEFAULT false,
    scp_base_url text,
    sbi_alternatives_set boolean NOT NULL DEFAULT false,
    product_catalog_base_url text,
    balance_management_base_url text,
    subscriber_management_base_url text NOT NULL,
    customer_products_set boolean NOT NULL DEFAULT false,
    rating_database_url text NOT NULL,
    idempotency_key_ttl_seconds bigint NOT NULL,
    settlement_retry_seconds bigint,
    sms_session_timeout_seconds bigint,
    credit_session_validity_seconds bigint,
    idempotency_wait_poll_ms bigint NOT NULL,
    idempotency_wait_max_ms bigint NOT NULL,
    idempotency_claim_seconds bigint,
    redis_url text NOT NULL,
    redis_mode text,
    redis_pool_size bigint,
    doris_host text NOT NULL,
    doris_port bigint NOT NULL,
    doris_load_urls_set boolean NOT NULL DEFAULT false,
    doris_user text NOT NULL,
    doris_password text NOT NULL,
    doris_database text NOT NULL,
    cdr_event_bus_brokers text,
    cdr_event_bus_topic text,
    cdr_direct_insert boolean,
    cdr_batch_size bigint,
    cdr_flush_interval_ms bigint,
    cdr_outage_buffer_rows bigint,
    cdr_journal_dir text,
    cdr_event_bus_flush_timeout_ms bigint NOT NULL,
    ai_quota_sizing_enabled boolean NOT NULL,
    ai_quota_multiplier_min numeric NOT NULL,
    ai_quota_multiplier_max numeric NOT NULL,
    quota_model_path text NOT NULL,
    ai_quota_latency_budget_us bigint NOT NULL,
    diameter_port bigint NOT NULL,
    diameter_lanes_per_connection bigint NOT NULL,
    cap_port bigint NOT NULL,
    rating_db_pool_size bigint NOT NULL,
    catalog_snapshot_refresh_interval_seconds bigint,
    usage_settlement_mode text,
    max_volume_grant_megabytes bigint,
    sms_rating_group bigint NOT NULL,
    strange_use_set boolean NOT NULL DEFAULT false,
    policy_counters_set boolean NOT NULL DEFAULT false,
    li_poi_set boolean NOT NULL DEFAULT false,
    oauth2_required boolean,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE chf.home_plmns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.visited_networks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.sepp_certificate_names (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE chf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE chf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.customer_products (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.setting(id) ON DELETE CASCADE,
    enabled boolean NOT NULL,
    default_offering_ids_set boolean NOT NULL DEFAULT false,
    cache_seconds bigint NOT NULL,
    UNIQUE (parent_id)
);
CREATE TABLE chf.default_offering_ids (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.customer_products(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.doris_load_urls (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.strange_use (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    hold_seconds bigint,
    quiet_seconds bigint,
    smsc_base_url text,
    answer_yes text,
    answer_no text,
    UNIQUE (parent_id)
);
CREATE TABLE chf.policy_counters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    policy_counter_id text NOT NULL,
    base_status text NOT NULL,
    period text NOT NULL,
    limits_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.limits (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.policy_counters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    spend numeric NOT NULL,
    status text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.li_poi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.setting(id) ON DELETE CASCADE,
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

CREATE SCHEMA dccf;
CREATE TABLE dccf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    redis_user text,
    redis_password_file text,
    port bigint NOT NULL,
    advertised_ipv4 text NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    told_parameters_set boolean NOT NULL DEFAULT false,
    scp_base_url text,
    sbi_alternatives_set boolean NOT NULL DEFAULT false,
    redis_url text NOT NULL,
    nrf_heartbeat_seconds bigint NOT NULL,
    mfaf_base_url text NOT NULL,
    amf_base_url text NOT NULL,
    nsacf_base_url text NOT NULL,
    nwdaf_base_url text NOT NULL,
    user_consent_policy text NOT NULL,
    oauth2_required boolean,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE dccf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES dccf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE dccf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES dccf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE dccf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES dccf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE dccf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES dccf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE dccf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES dccf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE dccf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES dccf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE dccf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES dccf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE dccf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES dccf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE dccf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES dccf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE dccf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES dccf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE dccf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES dccf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA dcsf;
CREATE TABLE dcsf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    advertised_ipv4 text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    told_parameters_set boolean NOT NULL DEFAULT false,
    self_base_url text NOT NULL,
    hss_base_url text NOT NULL,
    oauth2_required boolean NOT NULL,
    service_indication text NOT NULL,
    ims_domain_names_set boolean NOT NULL DEFAULT false,
    answer_time_ms bigint NOT NULL,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE dcsf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES dcsf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE dcsf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES dcsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE dcsf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES dcsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE dcsf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES dcsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE dcsf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES dcsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE dcsf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES dcsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE dcsf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES dcsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE dcsf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES dcsf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE dcsf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES dcsf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE dcsf.ims_domain_names (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES dcsf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA ddnmf;
CREATE TABLE ddnmf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    redis_user text,
    redis_password_file text,
    pc3a_bind_address text NOT NULL,
    pc3a_port bigint NOT NULL,
    pc3a_threads bigint,
    pc3a_max_connections bigint,
    advertised_ipv4 text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    aanf_base_url text NOT NULL,
    gba_bsf_base_url text NOT NULL,
    udm_base_url text NOT NULL,
    timeout_ms bigint,
    context_seconds bigint,
    fqdn text NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    redis_url text,
    redis_mode text CHECK (redis_mode IN ('single', 'cluster')),
    redis_pool_size bigint,
    state_name text,
    max_entries_per_ue bigint,
    applications_set boolean NOT NULL DEFAULT false,
    announce_minutes bigint,
    monitor_minutes bigint,
    match_minutes bigint,
    match_refresh_minutes bigint,
    max_offset_seconds bigint,
    match_report_max_age_seconds bigint,
    prose_charging_set boolean NOT NULL DEFAULT false
);
CREATE TABLE ddnmf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ddnmf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE ddnmf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ddnmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE ddnmf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ddnmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ddnmf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ddnmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE ddnmf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ddnmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE ddnmf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ddnmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ddnmf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ddnmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ddnmf.applications (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ddnmf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    os_id text NOT NULL,
    os_app_id text NOT NULL,
    prose_application_ids_set boolean NOT NULL DEFAULT false,
    announce boolean NOT NULL,
    monitor boolean NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ddnmf.prose_application_ids (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ddnmf.applications(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ddnmf.prose_charging (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ddnmf.setting(id) ON DELETE CASCADE,
    enabled boolean NOT NULL,
    chf_base_url text NOT NULL,
    mode text NOT NULL CHECK (mode IN ('ECUR', 'IEC', 'PEC')),
    announcing_rating_group bigint NOT NULL,
    monitoring_rating_group bigint NOT NULL,
    match_report_rating_group bigint NOT NULL,
    continue_on_chf_failure boolean NOT NULL,
    spool_dir text,
    UNIQUE (parent_id)
);

CREATE SCHEMA easdf;
CREATE TABLE easdf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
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
    dns_bind_addresses_set boolean NOT NULL DEFAULT false,
    dns_port bigint NOT NULL,
    dns_address_for_phones text NOT NULL,
    phone_networks_set boolean NOT NULL DEFAULT false,
    dns_servers_set boolean NOT NULL DEFAULT false,
    dns_server_timeout_ms bigint NOT NULL,
    smf_answer_time_ms bigint NOT NULL,
    answer_ttl_seconds bigint NOT NULL,
    max_contexts bigint NOT NULL,
    max_buffered_messages bigint NOT NULL,
    oauth2_required boolean NOT NULL,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE easdf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES easdf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE easdf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES easdf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE easdf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES easdf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE easdf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES easdf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE easdf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES easdf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE easdf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES easdf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE easdf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES easdf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE easdf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES easdf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE easdf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES easdf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE easdf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES easdf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE easdf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES easdf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE easdf.dns_bind_addresses (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES easdf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE easdf.phone_networks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES easdf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE easdf.dns_servers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES easdf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA ecs;
CREATE TABLE ecs.setting (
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
    nef_base_url text NOT NULL,
    self_base_url text NOT NULL,
    oauth2_required boolean NOT NULL,
    redis_url text,
    redis_mode text CHECK (redis_mode IN ('single', 'cluster')),
    redis_pool_size bigint,
    state_name text,
    max_registrations bigint NOT NULL,
    registration_max_lifetime_seconds bigint NOT NULL,
    max_subscriptions bigint NOT NULL,
    subscription_max_lifetime_seconds bigint NOT NULL,
    answer_lifetime_seconds bigint NOT NULL,
    edge_data_networks_set boolean NOT NULL DEFAULT false,
    providers_set boolean NOT NULL DEFAULT false,
    partners_set boolean NOT NULL DEFAULT false,
    max_common_servers bigint NOT NULL,
    consumers_set boolean NOT NULL DEFAULT false,
    capif_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE ecs.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE ecs.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE ecs.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ecs.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE ecs.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE ecs.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ecs.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ecs.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE ecs.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE ecs.edge_data_networks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnn text NOT NULL,
    snssai_set boolean NOT NULL DEFAULT false,
    snssai_sst bigint,
    snssai_sd text,
    dnais_set boolean NOT NULL DEFAULT false,
    tais_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE ecs.dnais (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.edge_data_networks(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ecs.tais (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.edge_data_networks(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    tac text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ecs.providers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE ecs.value (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.providers(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ecs.partners (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    name text NOT NULL,
    ecs_base_url text NOT NULL,
    nrf_base_url text,
    caller text,
    federation_id text,
    provider text,
    shares_set boolean NOT NULL DEFAULT false,
    networks_set boolean NOT NULL DEFAULT false,
    offers_set boolean NOT NULL DEFAULT false,
    snssai_set boolean NOT NULL DEFAULT false,
    snssai_sst bigint,
    snssai_sd text,
    dnn text,
    UNIQUE (parent_id, position)
);
CREATE TABLE ecs.shares (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.partners(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ecs.networks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.partners(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE ecs.offers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.partners(id) ON DELETE CASCADE,
    key text NOT NULL,
    value_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE ecs.offers_value (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.offers(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ecs.consumers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ecs.capif (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.setting(id) ON DELETE CASCADE,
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
CREATE TABLE ecs.apis (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.capif(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ecs.resource_owner_apis (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.capif(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ecs.categories (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.capif(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE ecs.share_with (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ecs.capif(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA ees;
CREATE TABLE ees.setting (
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
    self_base_url text NOT NULL,
    oauth2_required boolean NOT NULL,
    redis_url text,
    redis_mode text CHECK (redis_mode IN ('single', 'cluster')),
    redis_pool_size bigint,
    state_name text,
    max_registrations bigint NOT NULL,
    registration_max_lifetime_seconds bigint NOT NULL,
    max_discovered bigint NOT NULL,
    providers_set boolean NOT NULL DEFAULT false,
    edge_charging_set boolean NOT NULL DEFAULT false,
    ecs_set boolean NOT NULL DEFAULT false,
    capif_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE ees.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ees.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE ees.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ees.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE ees.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ees.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ees.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ees.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE ees.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ees.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE ees.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ees.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ees.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ees.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ees.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ees.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE ees.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ees.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE ees.providers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ees.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE ees.value (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ees.providers(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ees.edge_charging (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ees.setting(id) ON DELETE CASCADE,
    enabled boolean,
    chf_base_url text,
    mode text CHECK (mode IN ('PEC', 'IEC')),
    registration_rating_group bigint,
    discovery_rating_group bigint,
    timeout_ms bigint,
    retry_interval_ms bigint,
    workers bigint,
    max_queued bigint,
    UNIQUE (parent_id)
);
CREATE TABLE ees.ecs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ees.setting(id) ON DELETE CASCADE,
    enabled boolean NOT NULL,
    base_url text NOT NULL,
    lifetime_seconds bigint NOT NULL,
    profile_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE ees.profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ees.ecs(id) ON DELETE CASCADE,
    ees_id text NOT NULL,
    prov_id text,
    eec_reg_conf boolean NOT NULL,
    app_locs_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE ees.app_locs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ees.profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ees.capif (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ees.setting(id) ON DELETE CASCADE,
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
CREATE TABLE ees.apis (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ees.capif(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ees.resource_owner_apis (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ees.capif(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ees.categories (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ees.capif(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE ees.share_with (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ees.capif(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA eir;
CREATE TABLE eir.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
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
    self_base_url text,
    equipment_lists_set boolean NOT NULL DEFAULT false,
    oauth2_required boolean,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE eir.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES eir.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE eir.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES eir.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE eir.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES eir.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE eir.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES eir.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE eir.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES eir.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE eir.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES eir.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE eir.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES eir.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE eir.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES eir.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE eir.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES eir.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE eir.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES eir.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE eir.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES eir.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE eir.equipment_lists (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES eir.setting(id) ON DELETE CASCADE,
    permitted_set boolean NOT NULL DEFAULT false,
    prohibited_set boolean NOT NULL DEFAULT false,
    tracked_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE eir.permitted (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES eir.equipment_lists(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE eir.prohibited (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES eir.equipment_lists(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE eir.tracked (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES eir.equipment_lists(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA gba_bsf;
CREATE TABLE gba_bsf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    advertised_ipv4 text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    told_parameters_set boolean NOT NULL DEFAULT false,
    oauth2_required boolean,
    ub_bind_address text NOT NULL,
    ub_port bigint NOT NULL,
    bsf_names_set boolean NOT NULL DEFAULT false,
    hss_base_url text NOT NULL,
    udm_base_url text NOT NULL,
    mnc_digits bigint NOT NULL CHECK (mnc_digits IN (2, 3)),
    key_lifetime_seconds bigint NOT NULL,
    push_key_max_seconds bigint NOT NULL,
    challenge_seconds bigint NOT NULL,
    max_failures bigint NOT NULL,
    max_keys bigint NOT NULL,
    timeout_ms bigint NOT NULL,
    nafs_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE gba_bsf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gba_bsf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE gba_bsf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gba_bsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE gba_bsf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gba_bsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE gba_bsf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gba_bsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE gba_bsf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gba_bsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE gba_bsf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gba_bsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE gba_bsf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gba_bsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE gba_bsf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gba_bsf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE gba_bsf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gba_bsf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE gba_bsf.bsf_names (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gba_bsf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE gba_bsf.nafs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gba_bsf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    certificate_name text NOT NULL,
    fqdns_set boolean NOT NULL DEFAULT false,
    gs_ids_set boolean NOT NULL DEFAULT false,
    required_gs_ids_set boolean NOT NULL DEFAULT false,
    naf_group text,
    private_identity boolean,
    push boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE gba_bsf.fqdns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gba_bsf.nafs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE gba_bsf.gs_ids (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gba_bsf.nafs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE gba_bsf.required_gs_ids (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gba_bsf.nafs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA gmlc;
CREATE TABLE gmlc.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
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
    self_base_url text,
    oauth2_required boolean,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE gmlc.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gmlc.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE gmlc.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gmlc.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE gmlc.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gmlc.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE gmlc.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gmlc.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE gmlc.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gmlc.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE gmlc.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gmlc.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE gmlc.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gmlc.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE gmlc.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gmlc.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE gmlc.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gmlc.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE gmlc.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gmlc.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE gmlc.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES gmlc.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA hello_nf;
CREATE TABLE hello_nf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    nrf_base_url text NOT NULL
);

CREATE SCHEMA hss;
CREATE TABLE hss.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    advertised_ipv4 text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    told_parameters_set boolean NOT NULL DEFAULT false,
    self_base_url text NOT NULL,
    oauth2_required boolean,
    store_max_entries bigint NOT NULL,
    store_max_entries_per_consumer bigint NOT NULL,
    repository_data_max_octets bigint NOT NULL,
    hss_group_id text,
    imsi_ranges_set boolean NOT NULL DEFAULT false,
    subscribers_set boolean NOT NULL DEFAULT false,
    ims_private_identity_ranges_set boolean NOT NULL DEFAULT false,
    ims_public_identity_ranges_set boolean NOT NULL DEFAULT false,
    ims_subscriptions_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE hss.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.imsi_ranges (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start text,
    end_ text,
    pattern text,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.subscribers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    imsi text NOT NULL,
    k text NOT NULL,
    op text,
    opc text,
    amf text NOT NULL,
    sqn text NOT NULL,
    serving_nodes_set boolean NOT NULL DEFAULT false,
    serving_nodes_mme boolean,
    serving_nodes_sgsn boolean,
    serving_nodes_msc_vlr boolean,
    imei text,
    imeisv text,
    ue_context_in_pgw_data_set boolean NOT NULL DEFAULT false,
    allowed_mtc_providers_set boolean NOT NULL DEFAULT false,
    gba_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.ue_context_in_pgw_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.subscribers(id) ON DELETE CASCADE,
    pgw_info_set boolean NOT NULL DEFAULT false,
    emergency_fqdn text,
    emergency_plmn_id_set boolean NOT NULL DEFAULT false,
    emergency_plmn_id_mcc text,
    emergency_plmn_id_mnc text,
    emergency_ip_addr_set boolean NOT NULL DEFAULT false,
    emergency_ip_addr_ipv4_addr text,
    emergency_ip_addr_ipv6_addr text,
    emergency_ip_addr_ipv6_prefix text,
    emergency_registration_time text,
    UNIQUE (parent_id)
);
CREATE TABLE hss.pgw_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ue_context_in_pgw_data(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnn text NOT NULL,
    pgw_fqdn text NOT NULL,
    pgw_ip_addr_set boolean NOT NULL DEFAULT false,
    pgw_ip_addr_ipv4_addr text,
    pgw_ip_addr_ipv6_addr text,
    pgw_ip_addr_ipv6_prefix text,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    epdg_ind boolean,
    pcf_id text,
    registration_time text,
    wildcard_ind boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.allowed_mtc_providers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.subscribers(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.gba (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.subscribers(id) ON DELETE CASCADE,
    impi text NOT NULL,
    msisdn text,
    guss_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.guss (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.gba(id) ON DELETE CASCADE,
    bsf_info_set boolean NOT NULL DEFAULT false,
    uss_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.bsf_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.guss(id) ON DELETE CASCADE,
    uicc_type text,
    life_time bigint,
    security_features_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.security_features (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.bsf_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.uss (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.guss(id) ON DELETE CASCADE,
    position integer NOT NULL,
    uss_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.uss_uss (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.uss(id) ON DELETE CASCADE,
    gs_id bigint NOT NULL,
    gs_type bigint NOT NULL,
    ue_ids_set boolean NOT NULL DEFAULT false,
    naf_group text,
    flags_set boolean NOT NULL DEFAULT false,
    key_choice text,
    UNIQUE (parent_id)
);
CREATE TABLE hss.ue_ids (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.uss_uss(id) ON DELETE CASCADE,
    position integer NOT NULL,
    ue_id text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.flags (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.uss_uss(id) ON DELETE CASCADE,
    position integer NOT NULL,
    flag bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.ims_private_identity_ranges (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start text,
    end_ text,
    pattern text,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.ims_public_identity_ranges (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start text,
    end_ text,
    pattern text,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.ims_subscriptions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    private_identities_set boolean NOT NULL DEFAULT false,
    implicit_registration_sets_set boolean NOT NULL DEFAULT false,
    allowed_visited_networks_set boolean NOT NULL DEFAULT false,
    scscf_selection_assistance_info_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.private_identities (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ims_subscriptions(id) ON DELETE CASCADE,
    position integer NOT NULL,
    impi text NOT NULL,
    imsi text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.implicit_registration_sets (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ims_subscriptions(id) ON DELETE CASCADE,
    position integer NOT NULL,
    public_identities_set boolean NOT NULL DEFAULT false,
    private_identities_set boolean NOT NULL DEFAULT false,
    profile_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.public_identities (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.implicit_registration_sets(id) ON DELETE CASCADE,
    position integer NOT NULL,
    impu text NOT NULL,
    barred boolean,
    repository_data_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.repository_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.public_identities(id) ON DELETE CASCADE,
    position integer NOT NULL,
    service_indication text NOT NULL,
    data_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.repository_data(id) ON DELETE CASCADE,
    bootstrap boolean,
    all_applications boolean,
    applications_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.applications (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.data(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.implicit_registration_sets_private_identities (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.implicit_registration_sets(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.implicit_registration_sets(id) ON DELETE CASCADE,
    ims_service_profiles_set boolean NOT NULL DEFAULT false,
    charging_info_set boolean NOT NULL DEFAULT false,
    charging_info_primary_event_charging_function_name text,
    charging_info_secondary_event_charging_function_name text,
    charging_info_primary_charging_collection_function_name text,
    charging_info_secondary_charging_collection_function_name text,
    service_level_trace_info_set boolean NOT NULL DEFAULT false,
    service_level_trace_info_service_level_trace_info text,
    service_priority_level_list_set boolean NOT NULL DEFAULT false,
    supported_features text,
    max_allowed_simul_reg bigint,
    service_priority_level bigint,
    UNIQUE (parent_id)
);
CREATE TABLE hss.ims_service_profiles (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    public_identifier_list_set boolean NOT NULL DEFAULT false,
    ifcs_set boolean NOT NULL DEFAULT false,
    cn_service_authorization_set boolean NOT NULL DEFAULT false,
    cn_service_authorization_subscribed_media_profile_id bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.public_identifier (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ims_service_profiles(id) ON DELETE CASCADE,
    position integer NOT NULL,
    public_identity_set boolean NOT NULL DEFAULT false,
    public_identity_ims_public_id text,
    public_identity_identity_type text,
    public_identity_irs_is_default boolean,
    public_identity_alias_group_id text,
    display_name text,
    ims_service_priority_set boolean NOT NULL DEFAULT false,
    service_level_trace_info_set boolean NOT NULL DEFAULT false,
    service_level_trace_info_service_level_trace_info text,
    barring_indicator boolean,
    wildcarded_impu text,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.ims_service_priority (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.public_identifier(id) ON DELETE CASCADE,
    service_priority_level_list_set boolean NOT NULL DEFAULT false,
    service_priority_level bigint,
    messaging_priority boolean,
    UNIQUE (parent_id)
);
CREATE TABLE hss.service_priority_level (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ims_service_priority(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.ifcs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ims_service_profiles(id) ON DELETE CASCADE,
    ifc_list_set boolean NOT NULL DEFAULT false,
    cscf_filter_set_id_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.ifc (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ifcs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    priority bigint NOT NULL,
    trigger_set boolean NOT NULL DEFAULT false,
    app_server_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.trigger (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ifc(id) ON DELETE CASCADE,
    condition_type text NOT NULL,
    spt_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.spt (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.trigger(id) ON DELETE CASCADE,
    position integer NOT NULL,
    condition_negated boolean NOT NULL,
    spt_group_set boolean NOT NULL DEFAULT false,
    reg_type_set boolean NOT NULL DEFAULT false,
    request_uri text,
    sip_method text,
    sip_header_set boolean NOT NULL DEFAULT false,
    sip_header_header text,
    sip_header_content text,
    session_case text,
    session_description_set boolean NOT NULL DEFAULT false,
    session_description_line text,
    session_description_content text,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.spt_group (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.spt(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.reg_type (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.spt(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.app_server (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ifc(id) ON DELETE CASCADE,
    as_uri text NOT NULL,
    session_continue boolean,
    service_info_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.service_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.app_server(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.cscf_filter_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ifcs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.profile_service_priority_level (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.allowed_visited_networks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ims_subscriptions(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.scscf_selection_assistance_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ims_subscriptions(id) ON DELETE CASCADE,
    scscf_capability_list_set boolean NOT NULL DEFAULT false,
    scscf_names_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.scscf_capability_list (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.scscf_selection_assistance_info(id) ON DELETE CASCADE,
    mandatory_capability_list_set boolean NOT NULL DEFAULT false,
    optional_capability_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.mandatory_capability (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.scscf_capability_list(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.optional_capability (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.scscf_capability_list(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.scscf_names (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.scscf_selection_assistance_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA icscf;
CREATE TABLE icscf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    advertised_ipv4 text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    hss_base_url text NOT NULL,
    sip_bind_address text NOT NULL,
    sip_port bigint NOT NULL,
    sip_own_uris_set boolean NOT NULL DEFAULT false,
    sip_trusted_networks_set boolean NOT NULL DEFAULT false,
    sip_max_transactions bigint NOT NULL,
    scscf_response_timeout_ms bigint NOT NULL,
    scscfs_set boolean NOT NULL DEFAULT false,
    hss_worker_threads bigint NOT NULL,
    hss_max_pending_queries bigint NOT NULL
);
CREATE TABLE icscf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES icscf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE icscf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES icscf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE icscf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES icscf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE icscf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES icscf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE icscf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES icscf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE icscf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES icscf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE icscf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES icscf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE icscf.sip_own_uris (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES icscf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE icscf.sip_trusted_networks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES icscf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE icscf.scscfs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES icscf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    server_name text NOT NULL,
    sip_uri text NOT NULL,
    capabilities_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE icscf.capabilities (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES icscf.scscfs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA imsas;
CREATE TABLE imsas.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    advertised_ipv4 text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    told_parameters_set boolean NOT NULL DEFAULT false,
    self_base_url text NOT NULL,
    hss_base_url text NOT NULL,
    oauth2_required boolean,
    sip_bind_address text NOT NULL,
    sip_port bigint NOT NULL,
    sip_route_uri text NOT NULL,
    sip_trusted_networks_set boolean NOT NULL DEFAULT false,
    sip_worker_threads bigint NOT NULL,
    sip_max_pending_requests bigint NOT NULL,
    sip_max_transactions bigint NOT NULL,
    data_channel_control boolean NOT NULL,
    dcsf_notification_uri text NOT NULL,
    dcsf_answer_time_ms bigint NOT NULL,
    max_calls bigint NOT NULL,
    store_max_entries bigint NOT NULL,
    store_max_entries_per_consumer bigint NOT NULL,
    subscription_max_lifetime_seconds bigint NOT NULL,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE imsas.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES imsas.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE imsas.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES imsas.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE imsas.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES imsas.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE imsas.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES imsas.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE imsas.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES imsas.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE imsas.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES imsas.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE imsas.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES imsas.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE imsas.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES imsas.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE imsas.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES imsas.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE imsas.sip_trusted_networks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES imsas.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA imsgwf;
CREATE TABLE imsgwf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    advertised_ipv4 text NOT NULL,
    hss_base_url text NOT NULL,
    identity_cache_seconds bigint NOT NULL,
    sip_bind_address text NOT NULL,
    sip_port bigint NOT NULL,
    sip_route_uri text NOT NULL,
    sip_trusted_networks_set boolean NOT NULL DEFAULT false,
    sip_worker_threads bigint NOT NULL,
    sip_max_pending_requests bigint NOT NULL,
    sip_max_transactions bigint NOT NULL,
    max_calls bigint NOT NULL,
    charging_interface text NOT NULL CHECK (charging_interface IN ('ro', 'nchf')),
    chf_base_url text NOT NULL,
    chf_diameter_host text NOT NULL,
    chf_diameter_port bigint NOT NULL,
    diameter_origin_host text NOT NULL,
    diameter_origin_realm text NOT NULL,
    diameter_destination_realm text NOT NULL,
    ro_answer_timeout_ms bigint NOT NULL,
    diameter_watchdog_seconds bigint NOT NULL,
    rating_group bigint NOT NULL,
    requested_seconds bigint NOT NULL,
    reauthorise_before_seconds bigint NOT NULL,
    charge_terminating boolean NOT NULL,
    continue_uncharged boolean NOT NULL
);
CREATE TABLE imsgwf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES imsgwf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE imsgwf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES imsgwf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE imsgwf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES imsgwf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE imsgwf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES imsgwf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE imsgwf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES imsgwf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE imsgwf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES imsgwf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE imsgwf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES imsgwf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE imsgwf.sip_trusted_networks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES imsgwf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA li_admf;
CREATE TABLE li_admf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    hi1_port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    database_url text NOT NULL,
    db_pool_size bigint NOT NULL,
    public_base_url text NOT NULL,
    endpoint_id_set boolean NOT NULL DEFAULT false,
    endpoint_id_country_code text,
    endpoint_id_unique_identifier text,
    national_profile_set boolean NOT NULL DEFAULT false,
    national_profile_owner text,
    national_profile_version text,
    supported_etsi_versions_set boolean NOT NULL DEFAULT false,
    lea_bindings_set boolean NOT NULL DEFAULT false,
    x1_admf_identifier text,
    x1_version text,
    network_elements_set boolean NOT NULL DEFAULT false,
    poi_identifier_association_events text,
    cc_capable boolean,
    reconcile_interval_seconds bigint,
    retry_interval_seconds bigint,
    maximum_list_records bigint,
    extra_document_content_types_set boolean NOT NULL DEFAULT false,
    keepalive_interval_seconds bigint,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE li_admf.supported_etsi_versions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES li_admf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE li_admf.lea_bindings (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES li_admf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    peer_cert_cn text,
    country_code text,
    unique_identifier text,
    UNIQUE (parent_id, position)
);
CREATE TABLE li_admf.network_elements (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES li_admf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    name text,
    role text,
    ne_identifier text,
    x1_url text,
    peer_cert_cn text,
    target_elements_set boolean NOT NULL DEFAULT false,
    cc_capable boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE li_admf.target_elements (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES li_admf.network_elements(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('supiimsi', 'supinai', 'imsi', 'nai', 'peiImei', 'peiImeisv', 'gpsiMsisdn', 'gpsiNai')),
    UNIQUE (parent_id, position)
);
CREATE TABLE li_admf.extra_document_content_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES li_admf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA li_mdf;
CREATE TABLE li_mdf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    redis_user text,
    redis_password_file text,
    x1_port bigint NOT NULL,
    x2x3_port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    redis_url text NOT NULL,
    ne_identifier text NOT NULL,
    network_identifier_set boolean NOT NULL DEFAULT false,
    network_identifier_operator_identifier text,
    network_identifier_network_element_identifier text,
    delivery_country_code text,
    authorization_country_code text,
    interception_point_id text,
    x2x3_set boolean NOT NULL DEFAULT false,
    x2x3_bind_address text,
    x2x3_max_pdu_bytes bigint,
    hi2_set boolean NOT NULL DEFAULT false,
    x1_keepalive_set boolean NOT NULL DEFAULT false,
    x1_keepalive_time_p2_seconds bigint,
    x1_keepalive_time_p1_seconds bigint,
    x1_keepalive_time_p3_seconds bigint,
    x1_keepalive_allow_deactivate_all boolean
);
CREATE TABLE li_mdf.hi2 (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES li_mdf.setting(id) ON DELETE CASCADE,
    reconnect_interval_seconds bigint,
    keepalive_time1_seconds bigint,
    keepalive_time3_seconds bigint,
    buffer_capacity_bytes bigint,
    sni text,
    UNIQUE (parent_id)
);

CREATE SCHEMA li_mdf3;
CREATE TABLE li_mdf3.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    redis_user text,
    redis_password_file text,
    x1_port bigint NOT NULL,
    x2x3_port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    redis_url text NOT NULL,
    ne_identifier text NOT NULL,
    network_identifier_set boolean NOT NULL DEFAULT false,
    network_identifier_operator_identifier text,
    network_identifier_network_element_identifier text,
    delivery_country_code text,
    authorization_country_code text,
    interception_point_id text,
    x2x3_set boolean NOT NULL DEFAULT false,
    x2x3_bind_address text,
    x2x3_max_pdu_bytes bigint,
    x1_keepalive_set boolean NOT NULL DEFAULT false,
    x1_keepalive_time_p2_seconds bigint,
    x1_keepalive_time_p1_seconds bigint,
    x1_keepalive_time_p3_seconds bigint,
    x1_keepalive_allow_deactivate_all boolean,
    hi3_set boolean NOT NULL DEFAULT false,
    cc_pdu_form text
);
CREATE TABLE li_mdf3.hi3 (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES li_mdf3.setting(id) ON DELETE CASCADE,
    reconnect_interval_seconds bigint,
    keepalive_time1_seconds bigint,
    keepalive_time3_seconds bigint,
    buffer_capacity_bytes bigint,
    sni text,
    UNIQUE (parent_id)
);

CREATE SCHEMA lmf;
CREATE TABLE lmf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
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
    self_base_url text,
    oauth2_required boolean,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE lmf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES lmf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE lmf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES lmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE lmf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES lmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE lmf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES lmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE lmf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES lmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE lmf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES lmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE lmf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES lmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE lmf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES lmf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE lmf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES lmf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE lmf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES lmf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE lmf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES lmf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA mcp_server;
CREATE TABLE mcp_server.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    comment text,
    pii_audit_database_url text NOT NULL,
    balance_management_base_url text,
    chf_base_url text,
    product_catalog_base_url text,
    nrf_base_url text,
    agents_set boolean NOT NULL DEFAULT false,
    rating_database_url text NOT NULL,
    cdr_host text NOT NULL,
    cdr_port bigint NOT NULL,
    cdr_user text NOT NULL,
    cdr_password text NOT NULL,
    cdr_database text NOT NULL
);
CREATE TABLE mcp_server.agents (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mcp_server.setting(id) ON DELETE CASCADE,
    customer_agent_set boolean NOT NULL DEFAULT false,
    revenue_agent_set boolean NOT NULL DEFAULT false,
    ops_agent_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE mcp_server.customer_agent (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mcp_server.agents(id) ON DELETE CASCADE,
    comment text,
    tools_set boolean NOT NULL DEFAULT false,
    pinned_subject text,
    UNIQUE (parent_id)
);
CREATE TABLE mcp_server.tools (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mcp_server.customer_agent(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE mcp_server.revenue_agent (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mcp_server.agents(id) ON DELETE CASCADE,
    comment text,
    tools_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE mcp_server.revenue_agent_tools (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mcp_server.revenue_agent(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE mcp_server.ops_agent (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mcp_server.agents(id) ON DELETE CASCADE,
    comment text,
    tools_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE mcp_server.ops_agent_tools (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mcp_server.ops_agent(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA mfaf;
CREATE TABLE mfaf.setting (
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
    redis_url text NOT NULL,
    nrf_heartbeat_seconds bigint NOT NULL,
    event_bus_brokers text NOT NULL,
    event_bus_topic text NOT NULL,
    event_bus_group_id text NOT NULL,
    event_bus_flush_timeout_ms bigint NOT NULL,
    event_bus_poll_timeout_ms bigint NOT NULL,
    fetch_buffer_ttl_seconds bigint NOT NULL,
    oauth2_required boolean,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE mfaf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mfaf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE mfaf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mfaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE mfaf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mfaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE mfaf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mfaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE mfaf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mfaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE mfaf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mfaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE mfaf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mfaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE mfaf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mfaf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE mfaf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mfaf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE mfaf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mfaf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE mfaf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mfaf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA mmsc;
CREATE TABLE mmsc.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    mm1_bind_address text NOT NULL,
    mm1_port bigint NOT NULL,
    mm1_threads bigint NOT NULL,
    mm1_max_connections bigint NOT NULL,
    advertised_ipv4 text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    bsf_base_url text NOT NULL,
    udm_base_url text NOT NULL,
    timeout_ms bigint NOT NULL,
    dnn text NOT NULL,
    database_url text NOT NULL,
    db_pool_size bigint NOT NULL,
    message_id_domain text NOT NULL,
    max_recipients bigint NOT NULL,
    max_content_octets bigint NOT NULL,
    default_validity_seconds bigint,
    max_validity_seconds bigint,
    acknowledge_seconds bigint,
    mms_charging_set boolean NOT NULL DEFAULT false
);
CREATE TABLE mmsc.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mmsc.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE mmsc.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mmsc.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE mmsc.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mmsc.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE mmsc.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mmsc.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE mmsc.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mmsc.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE mmsc.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mmsc.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE mmsc.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mmsc.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE mmsc.mms_charging (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mmsc.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    rating_group bigint NOT NULL,
    retrieval_mode text NOT NULL CHECK (retrieval_mode IN ('ECUR', 'IEC', 'PEC')),
    continue_on_chf_failure boolean NOT NULL,
    spool_dir text,
    UNIQUE (parent_id)
);

CREATE SCHEMA n3iwf;
CREATE TABLE n3iwf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    metrics_bind_address text,
    n3iwf_id bigint,
    node_name text,
    mcc text,
    mnc text,
    amf_hosts_set boolean NOT NULL DEFAULT false,
    amf_port bigint,
    amf_reconnect_seconds bigint,
    supported_areas_set boolean NOT NULL DEFAULT false,
    ike_address text,
    ike_identity text,
    ike_algorithms_set boolean NOT NULL DEFAULT false,
    esp_algorithms_set boolean NOT NULL DEFAULT false,
    narrow_traffic_selectors boolean,
    gre_protocol_type boolean,
    certificate_path text,
    private_key_path text,
    inner_network text,
    inner_interface text,
    nas_tcp_port bigint,
    n3_address text,
    receive_buffer_kilobytes bigint,
    max_phones bigint,
    cookie_threshold bigint,
    retransmit_ms bigint,
    retransmissions bigint,
    establishment_seconds bigint,
    liveness_seconds bigint
);
CREATE TABLE n3iwf.amf_hosts (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES n3iwf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE n3iwf.supported_areas (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES n3iwf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    tac text,
    slices_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE n3iwf.slices (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES n3iwf.supported_areas(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE n3iwf.ike_algorithms (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES n3iwf.setting(id) ON DELETE CASCADE,
    encryption_set boolean NOT NULL DEFAULT false,
    integrity_set boolean NOT NULL DEFAULT false,
    prf_set boolean NOT NULL DEFAULT false,
    groups_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE n3iwf.encryption (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES n3iwf.ike_algorithms(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE n3iwf.integrity (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES n3iwf.ike_algorithms(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE n3iwf.prf (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES n3iwf.ike_algorithms(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE n3iwf.groups (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES n3iwf.ike_algorithms(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE n3iwf.esp_algorithms (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES n3iwf.setting(id) ON DELETE CASCADE,
    encryption_set boolean NOT NULL DEFAULT false,
    integrity_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE n3iwf.esp_algorithms_encryption (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES n3iwf.esp_algorithms(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE n3iwf.esp_algorithms_integrity (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES n3iwf.esp_algorithms(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA nef;
CREATE TABLE nef.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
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
    bsf_base_url text,
    udm_base_url text NOT NULL,
    aanf_base_url text,
    nsacf_base_url text,
    hss_base_url text NOT NULL,
    ucmf_base_url text,
    nwdaf_base_url text,
    analytics_exposure_set boolean NOT NULL DEFAULT false,
    analytics_exposure_hide_dnn_and_slice boolean,
    analytics_exposure_hide_network_area boolean,
    af_services_set boolean NOT NULL DEFAULT false,
    amf_base_urls_set boolean NOT NULL DEFAULT false,
    application_functions_set boolean NOT NULL DEFAULT false,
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
    store_sweep_interval_seconds bigint NOT NULL,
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

CREATE SCHEMA nrf;
CREATE TABLE nrf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    redis_user text,
    redis_password_file text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    access_token_authorization boolean,
    oauth2_required boolean,
    heartbeat_sweep_interval_seconds bigint,
    home_plmns_set boolean NOT NULL DEFAULT false,
    sepp_base_url text,
    sepp_certificate_names_set boolean NOT NULL DEFAULT false,
    partner_networks_set boolean NOT NULL DEFAULT false,
    redis_url text,
    redis_mode text CHECK (redis_mode IN ('single', 'cluster')),
    redis_pool_size bigint,
    state_name text,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE nrf.home_plmns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nrf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nrf.sepp_certificate_names (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nrf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nrf.partner_networks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nrf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_set boolean NOT NULL DEFAULT false,
    plmn_mcc text,
    plmn_mnc text,
    nrf_api_root text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA nsacf;
CREATE TABLE nsacf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    advertised_ipv4 text NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    told_parameters_set boolean NOT NULL DEFAULT false,
    scp_base_url text,
    sbi_alternatives_set boolean NOT NULL DEFAULT false,
    eac_activation_percent bigint NOT NULL,
    slices_set boolean NOT NULL DEFAULT false,
    home_plmns_set boolean NOT NULL DEFAULT false,
    nsac_service_area text,
    primary_nsacf_base_url text,
    primary__set boolean NOT NULL DEFAULT false,
    roaming_partners_set boolean NOT NULL DEFAULT false,
    oauth2_required boolean,
    management_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE nsacf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nsacf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nsacf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nsacf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE nsacf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nsacf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nsacf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nsacf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nsacf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nsacf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nsacf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nsacf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nsacf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nsacf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nsacf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nsacf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nsacf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nsacf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE nsacf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nsacf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE nsacf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nsacf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nsacf.slices (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nsacf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint NOT NULL,
    sd text,
    max_ues bigint NOT NULL,
    max_pdus bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nsacf.home_plmns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nsacf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nsacf.primary (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nsacf.setting(id) ON DELETE CASCADE,
    service_areas_set boolean NOT NULL DEFAULT false,
    ues_per_request bigint,
    pdus_per_request bigint,
    reserved_percent bigint,
    rebalance_seconds bigint,
    UNIQUE (parent_id)
);
CREATE TABLE nsacf.service_areas (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nsacf.primary(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nsacf.roaming_partners (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nsacf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_set boolean NOT NULL DEFAULT false,
    plmn_mcc text,
    plmn_mnc text,
    nsacf_base_url text,
    slices_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE nsacf.roaming_partners_slices (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nsacf.roaming_partners(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint NOT NULL,
    sd text,
    first_ues bigint,
    max_ues bigint,
    first_pdus bigint,
    max_pdus bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE nsacf.management (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nsacf.setting(id) ON DELETE CASCADE,
    function_dn text,
    manager_certificate_names_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nsacf.manager_certificate_names (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nsacf.management(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA nsms;
CREATE TABLE nsms.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    redis_user text,
    redis_password_file text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    self_base_url text NOT NULL,
    redis_url text,
    redis_mode text CHECK (redis_mode IN ('single', 'cluster')),
    redis_pool_size bigint,
    state_name text,
    base_dn text,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    manager_certificate_names_set boolean NOT NULL DEFAULT false,
    core_subnet_manager_set boolean NOT NULL DEFAULT false,
    core_subnet_manager_mns_root text,
    core_subnet_manager_base_dn text,
    radio_and_transport_set boolean NOT NULL DEFAULT false,
    radio_and_transport_dl_latency_ms numeric,
    radio_and_transport_ul_latency_ms numeric,
    reapply_seconds bigint,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE nsms.manager_certificate_names (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nsms.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA nssaaf;
CREATE TABLE nssaaf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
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
    udm_base_url text NOT NULL,
    self_base_url text NOT NULL,
    slices_set boolean NOT NULL DEFAULT false,
    realms_set boolean NOT NULL DEFAULT false,
    radius_nas_identifier text NOT NULL,
    radius_timeout_ms bigint NOT NULL,
    radius_attempts bigint NOT NULL,
    radius_bind_address text NOT NULL,
    radius_disconnect_port bigint NOT NULL,
    login_seconds bigint NOT NULL,
    max_logins bigint NOT NULL,
    oauth2_required boolean NOT NULL,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE nssaaf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssaaf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nssaaf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssaaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE nssaaf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssaaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssaaf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssaaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssaaf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssaaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssaaf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssaaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssaaf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssaaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssaaf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssaaf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nssaaf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssaaf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssaaf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssaaf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssaaf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssaaf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssaaf.slices (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssaaf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint NOT NULL,
    sd text,
    aaa_servers_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssaaf.aaa_servers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssaaf.slices(id) ON DELETE CASCADE,
    position integer NOT NULL,
    host text NOT NULL,
    port bigint NOT NULL,
    secret_file text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssaaf.realms (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssaaf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    realm text NOT NULL,
    aaa_servers_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssaaf.realms_aaa_servers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssaaf.realms(id) ON DELETE CASCADE,
    position integer NOT NULL,
    host text NOT NULL,
    port bigint NOT NULL,
    secret_file text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA nssf;
CREATE TABLE nssf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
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
    self_base_url text,
    oauth2_required boolean,
    home_plmns_set boolean NOT NULL DEFAULT false,
    sepp_base_url text,
    sepp_certificate_names_set boolean NOT NULL DEFAULT false,
    partner_networks_set boolean NOT NULL DEFAULT false,
    inter_plmn_fqdn text,
    inter_plmn_nrf_api_root text,
    slice_load_set boolean NOT NULL DEFAULT false,
    slice_load_enabled boolean,
    slice_load_nwdaf_base_url text,
    slice_load_max_load_percent bigint,
    slice_load_poll_interval_seconds bigint,
    network_slices_set boolean NOT NULL DEFAULT false,
    slice_mappings_set boolean NOT NULL DEFAULT false,
    slice_restrictions_set boolean NOT NULL DEFAULT false,
    management_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE nssf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nssf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nssf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.home_plmns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.sepp_certificate_names (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.partner_networks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_set boolean NOT NULL DEFAULT false,
    plmn_mcc text,
    plmn_mnc text,
    nssf_api_root text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.network_slices (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    s_nssai_set boolean NOT NULL DEFAULT false,
    s_nssai_sst bigint,
    s_nssai_sd text,
    nsi_id text,
    nrf_disc_uri text,
    amf_sets_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.amf_sets (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.network_slices(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.slice_mappings (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    home_plmn_id_set boolean NOT NULL DEFAULT false,
    home_plmn_id_mcc text,
    home_plmn_id_mnc text,
    mapping_of_nssai_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.mapping_of_nssai (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.slice_mappings(id) ON DELETE CASCADE,
    position integer NOT NULL,
    serving_snssai_set boolean NOT NULL DEFAULT false,
    serving_snssai_sst bigint,
    serving_snssai_sd text,
    home_snssai_set boolean NOT NULL DEFAULT false,
    home_snssai_sst bigint,
    home_snssai_sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.slice_restrictions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    home_plmn_id_set boolean NOT NULL DEFAULT false,
    home_plmn_id_mcc text,
    home_plmn_id_mnc text,
    home_plmn_id_list_set boolean NOT NULL DEFAULT false,
    roaming_restriction boolean,
    s_nssai_list_set boolean NOT NULL DEFAULT false,
    tai_list_set boolean NOT NULL DEFAULT false,
    tai_range_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.home_plmn_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.slice_restrictions(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.s_nssai (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.slice_restrictions(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint NOT NULL,
    sd text,
    sd_ranges_set boolean NOT NULL DEFAULT false,
    wildcard_sd text CHECK (wildcard_sd IN ('True')),
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.sd_ranges (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.s_nssai(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start text,
    end_ text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.tai (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.slice_restrictions(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    tac text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.tai_range (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.slice_restrictions(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    tac_range_list_set boolean NOT NULL DEFAULT false,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.tac_range (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.tai_range(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start text,
    end_ text,
    pattern text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssf.management (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.setting(id) ON DELETE CASCADE,
    function_dn text,
    manager_certificate_names_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nssf.manager_certificate_names (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssf.management(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA nssms;
CREATE TABLE nssms.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    redis_user text,
    redis_password_file text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    self_base_url text NOT NULL,
    redis_url text,
    redis_mode text CHECK (redis_mode IN ('single', 'cluster')),
    redis_pool_size bigint,
    state_name text,
    base_dn text,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    manager_certificate_names_set boolean NOT NULL DEFAULT false,
    managed_functions_set boolean NOT NULL DEFAULT false,
    capabilities_set boolean NOT NULL DEFAULT false,
    reapply_seconds bigint,
    max_reservation_seconds bigint,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE nssms.manager_certificate_names (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssms.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssms.managed_functions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssms.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dn text NOT NULL,
    mns_root text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nssms.capabilities (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssms.setting(id) ON DELETE CASCADE,
    dl_latency_ms numeric,
    ul_latency_ms numeric,
    dl_throughput_per_slice_set boolean NOT NULL DEFAULT false,
    dl_throughput_per_slice_gua_thpt numeric,
    dl_throughput_per_slice_max_thpt numeric,
    ul_throughput_per_slice_set boolean NOT NULL DEFAULT false,
    ul_throughput_per_slice_gua_thpt numeric,
    ul_throughput_per_slice_max_thpt numeric,
    tracking_areas_set boolean NOT NULL DEFAULT false,
    max_ues bigint,
    max_pdu_sessions bigint,
    UNIQUE (parent_id)
);
CREATE TABLE nssms.tracking_areas (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nssms.capabilities(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    tac text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA nswof;
CREATE TABLE nswof.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    advertised_ipv4 text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    ausf_base_url text NOT NULL,
    timeout_ms bigint NOT NULL,
    swa_bind_address text NOT NULL,
    swa_port bigint NOT NULL,
    swa_tls boolean NOT NULL,
    origin_host text NOT NULL,
    origin_realm text NOT NULL,
    wlan_peers_set boolean NOT NULL DEFAULT false,
    home_plmns_set boolean NOT NULL DEFAULT false,
    login_seconds bigint NOT NULL,
    max_logins bigint NOT NULL,
    session_seconds bigint NOT NULL,
    watchdog_seconds bigint NOT NULL
);
CREATE TABLE nswof.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nswof.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nswof.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nswof.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE nswof.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nswof.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nswof.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nswof.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nswof.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nswof.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nswof.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nswof.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nswof.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nswof.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nswof.wlan_peers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nswof.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nswof.home_plmns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nswof.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA nwdaf;
CREATE TABLE nwdaf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    redis_user text,
    redis_password_file text,
    port bigint NOT NULL,
    advertised_ipv4 text NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    told_parameters_set boolean NOT NULL DEFAULT false,
    scp_base_url text,
    sbi_alternatives_set boolean NOT NULL DEFAULT false,
    redis_url text NOT NULL,
    nrf_heartbeat_seconds bigint NOT NULL,
    notification_interval_seconds bigint NOT NULL,
    nf_load_default_nf_types_set boolean NOT NULL DEFAULT false,
    abnormal_sigma_threshold numeric NOT NULL,
    abnormal_large_rate_floor_octets bigint NOT NULL,
    abnormal_session_count_threshold bigint NOT NULL,
    abnormal_max_exception_level bigint NOT NULL,
    abnormal_confidence_full_at_sessions bigint NOT NULL,
    usage_model_set boolean NOT NULL DEFAULT false,
    location_facts_set boolean NOT NULL DEFAULT false,
    strange_use_set boolean NOT NULL DEFAULT false,
    strange_use_enabled boolean,
    strange_use_period_seconds bigint,
    strange_use_min_exception_level bigint,
    energy_static_watts_per_slice numeric NOT NULL,
    energy_joules_per_gigabyte numeric NOT NULL,
    feature_store_host text NOT NULL,
    feature_store_port bigint NOT NULL,
    feature_store_user text NOT NULL,
    feature_store_password text NOT NULL,
    feature_store_database text NOT NULL,
    feature_store_max_rows bigint NOT NULL,
    self_base_url text NOT NULL,
    dccf_base_url text NOT NULL,
    data_collection_set boolean NOT NULL DEFAULT false,
    fetch_buffer_ttl_seconds bigint NOT NULL,
    user_consent_policy text NOT NULL,
    role text NOT NULL,
    mtlf_base_url text NOT NULL,
    adrf_base_url text NOT NULL,
    ml_model_provision_set boolean NOT NULL DEFAULT false,
    mtlf_set boolean NOT NULL DEFAULT false,
    training_set boolean NOT NULL DEFAULT false,
    accuracy_monitoring_set boolean NOT NULL DEFAULT false,
    smf_base_url text,
    dispersion_set boolean NOT NULL DEFAULT false,
    dispersion_fixed_above_percent bigint,
    dispersion_camper_above_percent bigint,
    dispersion_high_above_percent bigint,
    dispersion_low_below_percent bigint,
    signalling_storm_set boolean NOT NULL DEFAULT false,
    sm_congestion_set boolean NOT NULL DEFAULT false,
    sm_congestion_medium_back_off_seconds bigint,
    sm_congestion_high_back_off_seconds bigint,
    oam_pm_base_url text,
    oam_pm_set boolean NOT NULL DEFAULT false,
    oam_cells_set boolean NOT NULL DEFAULT false,
    qos_sustainability_direction text,
    user_data_congestion_set boolean NOT NULL DEFAULT false,
    li_poi_set boolean NOT NULL DEFAULT false,
    oauth2_required boolean,
    charging_facts_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE nwdaf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.nf_load_default_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.usage_model (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    enabled boolean NOT NULL,
    window_seconds bigint NOT NULL,
    refresh_seconds bigint NOT NULL,
    lookback_seconds bigint NOT NULL,
    history_days bigint NOT NULL,
    usage_reporting_mode text NOT NULL CHECK (usage_reporting_mode IN ('cumulative', 'since_last_report')),
    min_samples bigint NOT NULL,
    retrain_seconds bigint NOT NULL,
    training_max_rows bigint NOT NULL,
    accuracy_tolerance numeric NOT NULL,
    accuracy_threshold bigint NOT NULL,
    min_inferences bigint NOT NULL,
    monitored_series bigint NOT NULL,
    abnormal_ratio numeric NOT NULL,
    floor_octets numeric NOT NULL,
    max_reported bigint NOT NULL,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.location_facts (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    still_after_seconds bigint,
    things_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.things (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.location_facts(id) ON DELETE CASCADE,
    position integer NOT NULL,
    supi_prefix text NOT NULL,
    area_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.area (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.things(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.data_collection (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    via_dccf boolean,
    nrf_status_nf_types_set boolean NOT NULL DEFAULT false,
    observation_window_seconds bigint,
    slice_quotas_set boolean NOT NULL DEFAULT false,
    nsacf_report_period_seconds bigint,
    max_collected_events bigint,
    holder_heartbeat_seconds bigint,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.nrf_status_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.data_collection(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.slice_quotas (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.data_collection(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint NOT NULL,
    sd text,
    max_ues bigint,
    max_pdus bigint,
    nsi_id text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.ml_model_provision (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    events_set boolean NOT NULL DEFAULT false,
    nf_types_set boolean NOT NULL DEFAULT false,
    accuracy_threshold bigint,
    holder_heartbeat_seconds bigint,
    retry_seconds bigint,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.events (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.ml_model_provision(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.ml_model_provision(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.mtlf (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    events_set boolean NOT NULL DEFAULT false,
    data_set_id text,
    min_samples bigint,
    accuracy_tolerance numeric,
    check_interval_seconds bigint,
    retrain_min_new_windows bigint,
    retrain_interval_seconds bigint,
    training_lease_seconds bigint,
    accuracy_threshold bigint,
    retrain_cooldown_seconds bigint,
    fl_client_set boolean NOT NULL DEFAULT false,
    fl_server_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.mtlf_events (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.mtlf(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.fl_client (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.mtlf(id) ON DELETE CASCADE,
    enabled boolean,
    script text,
    epochs bigint,
    learning_rate numeric,
    accuracy_tolerance numeric,
    default_max_response_seconds bigint,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.fl_server (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.mtlf(id) ON DELETE CASCADE,
    enabled boolean,
    aggregate_script text,
    round_grace_seconds bigint,
    repeat_interval_seconds bigint,
    federations_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.federations (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.fl_server(id) ON DELETE CASCADE,
    position integer NOT NULL,
    event text,
    ml_corre_id text,
    rounds bigint,
    min_clients bigint,
    max_res_time_seconds bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.training (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    python text,
    script text,
    workdir text,
    mlflow_tracking_uri text,
    timeout_seconds bigint,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.accuracy_monitoring (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    tolerance numeric,
    window_seconds bigint,
    truth_timeout_seconds bigint,
    check_interval_seconds bigint,
    min_inferences bigint,
    default_threshold bigint,
    min_report_interval_seconds bigint,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.signalling_storm (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    report_period_seconds bigint,
    threshold_period_seconds bigint,
    requests bigint,
    ue_requests bigint,
    ues bigint,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.oam_pm (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    mns_root text,
    mns_version text,
    jobs_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.jobs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.oam_pm(id) ON DELETE CASCADE,
    position integer NOT NULL,
    ioc_name text,
    measurement_category_list_set boolean NOT NULL DEFAULT false,
    granularity_period bigint,
    reporting_period bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.measurement_category (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.jobs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.oam_cells (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dn text,
    ncgi_set boolean NOT NULL DEFAULT false,
    tai_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.ncgi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.oam_cells(id) ON DELETE CASCADE,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    nr_cell_id text,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.tai (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.oam_cells(id) ON DELETE CASCADE,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    tac text,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.user_data_congestion (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    direction text,
    levels_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.levels (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.user_data_congestion(id) ON DELETE CASCADE,
    position integer NOT NULL,
    level bigint,
    below text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.li_poi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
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
CREATE TABLE nwdaf.charging_facts (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    chf_base_url text,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    UNIQUE (parent_id)
);

CREATE SCHEMA oam_gui_bff;
CREATE TABLE oam_gui_bff.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    product_catalog_base_url text NOT NULL,
    provisioning_base_url text NOT NULL,
    chf_base_url text,
    nrf_base_url text NOT NULL,
    static_dir text NOT NULL,
    server_cert_path text NOT NULL,
    server_key_path text NOT NULL,
    operator_ca_path text NOT NULL,
    client_cert_path text NOT NULL,
    client_key_path text NOT NULL,
    service_ca_path text NOT NULL,
    iam_database_url text NOT NULL,
    iam_db_pool_size bigint NOT NULL,
    audit_chain_key text NOT NULL,
    oidc_set boolean NOT NULL DEFAULT false,
    nf_config_set boolean NOT NULL DEFAULT false
);
CREATE TABLE oam_gui_bff.oidc (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_gui_bff.setting(id) ON DELETE CASCADE,
    issuer text,
    authorization_endpoint text,
    token_endpoint text,
    jwks_uri text,
    end_session_endpoint text,
    client_id text,
    client_secret_file text,
    redirect_uri text,
    post_logout_redirect_uri text,
    idp_ca_path text,
    acr_values text,
    mfa_amr_set boolean NOT NULL DEFAULT false,
    mfa_acr_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE oam_gui_bff.mfa_amr (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_gui_bff.oidc(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE oam_gui_bff.mfa_acr (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_gui_bff.oidc(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE oam_gui_bff.nf_config (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_gui_bff.setting(id) ON DELETE CASCADE,
    config_dir text,
    schema_dir text,
    editable_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE oam_gui_bff.editable (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_gui_bff.nf_config(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA oam_pm;
CREATE TABLE oam_pm.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    advertised_base_url text,
    tick_interval_ms bigint NOT NULL,
    system_dn text,
    mns_root text,
    mns_version text,
    min_granularity_seconds bigint,
    file_retention_seconds bigint,
    random_seed bigint,
    max_jobs bigint,
    max_subscriptions bigint,
    measured_objects_set boolean NOT NULL DEFAULT false,
    measurements_set boolean NOT NULL DEFAULT false,
    daily_profile_set boolean NOT NULL DEFAULT false,
    scenarios_set boolean NOT NULL DEFAULT false
);
CREATE TABLE oam_pm.measured_objects (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_pm.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dn text,
    ioc text,
    scale numeric,
    five_qis_set boolean NOT NULL DEFAULT false,
    snssais_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE oam_pm.five_qis (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_pm.measured_objects(id) ON DELETE CASCADE,
    position integer NOT NULL,
    five_qi bigint,
    factor numeric,
    UNIQUE (parent_id, position)
);
CREATE TABLE oam_pm.snssais (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_pm.measured_objects(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    factor numeric,
    UNIQUE (parent_id, position)
);
CREATE TABLE oam_pm.measurements (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_pm.setting(id) ON DELETE CASCADE,
    drb_ue_thp_dl_set boolean NOT NULL DEFAULT false,
    drb_ue_thp_dl_baseline numeric,
    drb_ue_thp_dl_noise_fraction numeric,
    drb_ue_thp_ul_set boolean NOT NULL DEFAULT false,
    drb_ue_thp_ul_baseline numeric,
    drb_ue_thp_ul_noise_fraction numeric,
    drb_air_if_delay_dl_set boolean NOT NULL DEFAULT false,
    drb_air_if_delay_dl_baseline numeric,
    drb_air_if_delay_dl_noise_fraction numeric,
    drb_air_if_delay_ul_set boolean NOT NULL DEFAULT false,
    drb_air_if_delay_ul_baseline numeric,
    drb_air_if_delay_ul_noise_fraction numeric,
    gtp_delay_ul_psa_upf_ngran_mean_set boolean NOT NULL DEFAULT false,
    gtp_delay_ul_psa_upf_ngran_mean_baseline numeric,
    gtp_delay_ul_psa_upf_ngran_mean_noise_fraction numeric,
    gtp_delay_dl_psa_upf_ngran_mean_set boolean NOT NULL DEFAULT false,
    gtp_delay_dl_psa_upf_ngran_mean_baseline numeric,
    gtp_delay_dl_psa_upf_ngran_mean_noise_fraction numeric,
    gtp_delay_dl_psa_upf_ue_mean_set boolean NOT NULL DEFAULT false,
    gtp_delay_dl_psa_upf_ue_mean_baseline numeric,
    gtp_delay_dl_psa_upf_ue_mean_noise_fraction numeric,
    gtp_delay_ul_psa_upf_ue_mean_set boolean NOT NULL DEFAULT false,
    gtp_delay_ul_psa_upf_ue_mean_baseline numeric,
    gtp_delay_ul_psa_upf_ue_mean_noise_fraction numeric,
    UNIQUE (parent_id)
);
CREATE TABLE oam_pm.daily_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_pm.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value numeric NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE oam_pm.scenarios (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_pm.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    name text,
    dn_contains text,
    start text,
    end_ text,
    multipliers_set boolean NOT NULL DEFAULT false,
    multipliers_drb_ue_thp_dl numeric,
    multipliers_drb_ue_thp_ul numeric,
    multipliers_drb_air_if_delay_dl numeric,
    multipliers_drb_air_if_delay_ul numeric,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA pcf;
CREATE TABLE pcf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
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
    chf_base_url text NOT NULL,
    self_base_url text NOT NULL,
    policy_counter_actions_set boolean NOT NULL DEFAULT false,
    bsf_base_url text,
    bsf_retry_seconds bigint,
    oauth2_required boolean,
    amf_base_url text,
    udm_base_url text,
    v2x_pc5_qos_flows_set boolean NOT NULL DEFAULT false,
    pc5_link_aggregate_bit_rate_bps bigint,
    ue_policy_plmn_set boolean NOT NULL DEFAULT false,
    ue_policy_plmn_mcc text,
    ue_policy_plmn_mnc text,
    default_session_ambr_set boolean NOT NULL DEFAULT false,
    default_session_ambr_uplink text,
    default_session_ambr_downlink text,
    dnn_policy_decisions_set boolean NOT NULL DEFAULT false,
    traffic_influence_resync_seconds bigint,
    traffic_influence_policies_set boolean NOT NULL DEFAULT false,
    nwdaf_base_url text,
    analytics_resync_seconds bigint,
    analytics_actions_set boolean NOT NULL DEFAULT false,
    media_component_policies_set boolean NOT NULL DEFAULT false,
    qos_reference_policies_set boolean NOT NULL DEFAULT false,
    background_data_set boolean NOT NULL DEFAULT false,
    charging_facts_set boolean NOT NULL DEFAULT false,
    access_policies_set boolean NOT NULL DEFAULT false,
    home_plmns_set boolean NOT NULL DEFAULT false,
    sepp_base_url text,
    sepp_certificate_names_set boolean NOT NULL DEFAULT false,
    partner_networks_set boolean NOT NULL DEFAULT false,
    inter_plmn_fqdn text,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE pcf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.policy_counter_actions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    policy_counter_id text NOT NULL,
    current_status text NOT NULL,
    sm_policy_decision_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.sm_policy_decision (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_counter_actions(id) ON DELETE CASCADE,
    sess_rules_set boolean NOT NULL DEFAULT false,
    pcc_rules_set boolean NOT NULL DEFAULT false,
    pcscf_rest_indication boolean,
    qos_decs_set boolean NOT NULL DEFAULT false,
    chg_decs_set boolean NOT NULL DEFAULT false,
    charging_info_set boolean NOT NULL DEFAULT false,
    chf_group_id text,
    traff_cont_decs_set boolean NOT NULL DEFAULT false,
    um_decs_set boolean NOT NULL DEFAULT false,
    qos_chars_set boolean NOT NULL DEFAULT false,
    qos_mon_decs_set boolean NOT NULL DEFAULT false,
    reflective_qo_s_timer bigint,
    conds_set boolean NOT NULL DEFAULT false,
    revalidation_time text,
    offline boolean,
    online boolean,
    offline_ch_only boolean,
    policy_ctrl_req_triggers_set boolean NOT NULL DEFAULT false,
    last_req_rule_data_set boolean NOT NULL DEFAULT false,
    last_req_usage_data_set boolean NOT NULL DEFAULT false,
    pra_infos_set boolean NOT NULL DEFAULT false,
    ipv4_index bigint,
    ipv6_index bigint,
    qos_flow_usage text,
    qos_mon_cap_repo_types_set boolean NOT NULL DEFAULT false,
    rel_cause text,
    supp_feat text,
    tsn_bridge_man_cont_set boolean NOT NULL DEFAULT false,
    tsn_bridge_man_cont_bridge_man_cont text,
    tsn_port_man_cont_dstt_set boolean NOT NULL DEFAULT false,
    tsn_port_man_cont_dstt_port_man_cont text,
    tsn_port_man_cont_dstt_port_num bigint,
    tsn_port_man_cont_nwtts_set boolean NOT NULL DEFAULT false,
    tsc_notif_uri text,
    tsc_notif_corre_id text,
    red_sess_indication boolean,
    ue_pol_cont text,
    slice_usg_ctrl_info_set boolean NOT NULL DEFAULT false,
    slice_usg_ctrl_info_pdu_sess_inactiv_timer bigint,
    vplmn_offload_infos_set boolean NOT NULL DEFAULT false,
    loc_offload_infos_set boolean NOT NULL DEFAULT false,
    vplmn_dl_ambr_set boolean NOT NULL DEFAULT false,
    session_recov_status text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.sess_rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    auth_sess_ambr_set boolean NOT NULL DEFAULT false,
    auth_sess_ambr_uplink text,
    auth_sess_ambr_downlink text,
    auth_def_qos_set boolean NOT NULL DEFAULT false,
    sess_rule_id text NOT NULL,
    ref_um_data text,
    ref_um_n3g_data text,
    ref_cond_data text,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.auth_def_qos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sess_rules(id) ON DELETE CASCADE,
    n5qi bigint,
    arp_set boolean NOT NULL DEFAULT false,
    arp_priority_level bigint,
    arp_preempt_cap text,
    arp_preempt_vuln text,
    priority_level bigint,
    aver_window bigint,
    max_data_burst_vol bigint,
    maxbr_ul text,
    maxbr_dl text,
    gbr_ul text,
    gbr_dl text,
    ext_max_data_burst_vol bigint,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.pcc_rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    flow_infos_set boolean NOT NULL DEFAULT false,
    app_id text,
    app_descriptor text,
    cont_ver bigint,
    proto_desc_dl_set boolean NOT NULL DEFAULT false,
    proto_desc_ul_set boolean NOT NULL DEFAULT false,
    pcc_rule_id text NOT NULL,
    precedence bigint,
    af_sig_protocol text,
    app_reloc boolean,
    eas_redis_ind boolean,
    ref_qos_data_set boolean NOT NULL DEFAULT false,
    ref_alt_qos_params_set boolean NOT NULL DEFAULT false,
    ref_tc_data_set boolean NOT NULL DEFAULT false,
    ref_chg_data_set boolean NOT NULL DEFAULT false,
    ref_chg_n3g_data_set boolean NOT NULL DEFAULT false,
    ref_um_data_set boolean NOT NULL DEFAULT false,
    ref_um_n3g_data_set boolean NOT NULL DEFAULT false,
    ref_cond_data text,
    ref_qos_mon_set boolean NOT NULL DEFAULT false,
    addr_preser_ind boolean,
    tscai_input_dl_set boolean NOT NULL DEFAULT false,
    tscai_input_ul_set boolean NOT NULL DEFAULT false,
    tscai_time_dom bigint,
    cap_bat_adaptation boolean,
    dd_notif_ctrl_set boolean NOT NULL DEFAULT false,
    dd_notif_ctrl2_set boolean NOT NULL DEFAULT false,
    dis_ue_notif boolean,
    pack_filt_all_prec bigint,
    nsc_supp_feats_set boolean NOT NULL DEFAULT false,
    call_info_set boolean NOT NULL DEFAULT false,
    traff_para_data_set boolean NOT NULL DEFAULT false,
    multi_modal_id text,
    exp_tran_ind boolean,
    ul_br_rec_ind boolean,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.flow_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    flow_description text,
    eth_flow_description_set boolean NOT NULL DEFAULT false,
    pack_filt_id text,
    packet_filter_usage boolean,
    tos_traffic_class text,
    spi text,
    flow_label text,
    flow_direction text,
    mpx_media_ul_infos_set boolean NOT NULL DEFAULT false,
    mpx_media_dl_infos_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.eth_flow_description (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.flow_infos(id) ON DELETE CASCADE,
    dest_mac_addr text,
    eth_type text NOT NULL,
    f_desc text,
    f_dir text,
    source_mac_addr text,
    vlan_tags_set boolean NOT NULL DEFAULT false,
    src_mac_addr_end text,
    dest_mac_addr_end text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.vlan_tags (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.eth_flow_description(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.mpx_media_ul_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.flow_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    ssrc_id bigint,
    payload_type bigint,
    identification_tag text,
    rtp_sdes_hdr_ext_id bigint,
    rtcp_packet_type bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.mpx_media_dl_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.flow_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    ssrc_id bigint,
    payload_type bigint,
    identification_tag text,
    rtp_sdes_hdr_ext_id bigint,
    rtcp_packet_type bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.proto_desc_dl (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    transport_proto text,
    rtp_header_ext_info_set boolean NOT NULL DEFAULT false,
    add_rtp_header_ext_info_set boolean NOT NULL DEFAULT false,
    rtp_payload_info_list_set boolean NOT NULL DEFAULT false,
    mri_transfer_info text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.rtp_header_ext_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.proto_desc_dl(id) ON DELETE CASCADE,
    rtp_header_ext_type text,
    rtp_header_ext_id bigint,
    long_format boolean,
    pdu_set_size_active boolean,
    pdu_set_pdu_count_active boolean,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.add_rtp_header_ext_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.proto_desc_dl(id) ON DELETE CASCADE,
    position integer NOT NULL,
    rtp_header_ext_type text,
    rtp_header_ext_id bigint,
    long_format boolean,
    pdu_set_size_active boolean,
    pdu_set_pdu_count_active boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.rtp_payload_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.proto_desc_dl(id) ON DELETE CASCADE,
    position integer NOT NULL,
    rtp_payload_type_list_set boolean NOT NULL DEFAULT false,
    rtp_payload_format text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.rtp_payload_type (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.rtp_payload_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.proto_desc_ul (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    transport_proto text,
    rtp_header_ext_info_set boolean NOT NULL DEFAULT false,
    add_rtp_header_ext_info_set boolean NOT NULL DEFAULT false,
    rtp_payload_info_list_set boolean NOT NULL DEFAULT false,
    mri_transfer_info text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.proto_desc_ul_rtp_header_ext_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.proto_desc_ul(id) ON DELETE CASCADE,
    rtp_header_ext_type text,
    rtp_header_ext_id bigint,
    long_format boolean,
    pdu_set_size_active boolean,
    pdu_set_pdu_count_active boolean,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.proto_desc_ul_add_rtp_header_ext_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.proto_desc_ul(id) ON DELETE CASCADE,
    position integer NOT NULL,
    rtp_header_ext_type text,
    rtp_header_ext_id bigint,
    long_format boolean,
    pdu_set_size_active boolean,
    pdu_set_pdu_count_active boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.proto_desc_ul_rtp_payload_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.proto_desc_ul(id) ON DELETE CASCADE,
    position integer NOT NULL,
    rtp_payload_type_list_set boolean NOT NULL DEFAULT false,
    rtp_payload_format text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.proto_desc_ul_rtp_payload_info_rtp_payload_type (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.proto_desc_ul_rtp_payload_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ref_qos_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ref_alt_qos_params (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ref_tc_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ref_chg_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ref_chg_n3g_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ref_um_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ref_um_n3g_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ref_qos_mon (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.tscai_input_dl (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    periodicity bigint,
    burst_arrival_time text,
    sur_time_in_num_msg bigint,
    sur_time_in_time bigint,
    burst_arrival_time_wnd_set boolean NOT NULL DEFAULT false,
    burst_arrival_time_wnd_start_time text,
    burst_arrival_time_wnd_stop_time text,
    periodicity_range_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.periodicity_range (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.tscai_input_dl(id) ON DELETE CASCADE,
    lower_bound bigint,
    upper_bound bigint,
    periodic_vals_set boolean NOT NULL DEFAULT false,
    add_periodic_vals_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.periodic_vals (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.periodicity_range(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.add_periodic_vals (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.periodicity_range(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.tscai_input_ul (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    periodicity bigint,
    burst_arrival_time text,
    sur_time_in_num_msg bigint,
    sur_time_in_time bigint,
    burst_arrival_time_wnd_set boolean NOT NULL DEFAULT false,
    burst_arrival_time_wnd_start_time text,
    burst_arrival_time_wnd_stop_time text,
    periodicity_range_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.tscai_input_ul_periodicity_range (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.tscai_input_ul(id) ON DELETE CASCADE,
    lower_bound bigint,
    upper_bound bigint,
    periodic_vals_set boolean NOT NULL DEFAULT false,
    add_periodic_vals_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.tscai_input_ul_periodicity_range_periodic_vals (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.tscai_input_ul_periodicity_range(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.tscai_input_ul_periodicity_range_add_periodic_vals (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.tscai_input_ul_periodicity_range(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.dd_notif_ctrl (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    notif_ctrl_inds_set boolean NOT NULL DEFAULT false,
    types_of_notif_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.notif_ctrl_inds (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dd_notif_ctrl(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.types_of_notif (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dd_notif_ctrl(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.dd_notif_ctrl2 (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    notif_ctrl_inds_set boolean NOT NULL DEFAULT false,
    types_of_notif_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.dd_notif_ctrl2_notif_ctrl_inds (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dd_notif_ctrl2(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.dd_notif_ctrl2_types_of_notif (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dd_notif_ctrl2(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.nsc_supp_feats (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.call_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    calling_party_addrs_set boolean NOT NULL DEFAULT false,
    callee_info_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.calling_party_addrs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.call_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.callee_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.call_info(id) ON DELETE CASCADE,
    called_party_addr text,
    request_party_addrs_set boolean NOT NULL DEFAULT false,
    called_assert_ids_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.request_party_addrs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.callee_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.called_assert_ids (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.callee_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.traff_para_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    period_ul bigint,
    period_dl bigint,
    req_traffic_paras_set boolean NOT NULL DEFAULT false,
    rep_freqs_set boolean NOT NULL DEFAULT false,
    dl_n6_jitter_thr bigint,
    rep_period bigint,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.req_traffic_paras (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traff_para_data(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.rep_freqs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traff_para_data(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.qos_decs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    qos_id text NOT NULL,
    n5qi bigint,
    maxbr_ul text,
    maxbr_dl text,
    gbr_ul text,
    gbr_dl text,
    arp_set boolean NOT NULL DEFAULT false,
    arp_priority_level bigint,
    arp_preempt_cap text,
    arp_preempt_vuln text,
    qnc boolean,
    priority_level bigint,
    aver_window bigint,
    max_data_burst_vol bigint,
    reflective_qos boolean,
    sharing_key_dl text,
    sharing_key_ul text,
    max_packet_loss_rate_dl bigint,
    max_packet_loss_rate_ul bigint,
    def_qos_flow_indication boolean,
    ext_max_data_burst_vol bigint,
    packet_delay_budget bigint,
    packet_error_rate text,
    pdu_set_qos_dl_set boolean NOT NULL DEFAULT false,
    pdu_set_qos_dl_pdu_set_delay_budget bigint,
    pdu_set_qos_dl_pdu_set_err_rate text,
    pdu_set_qos_dl_pdu_set_handling_info text,
    pdu_set_qos_ul_set boolean NOT NULL DEFAULT false,
    pdu_set_qos_ul_pdu_set_delay_budget bigint,
    pdu_set_qos_ul_pdu_set_err_rate text,
    pdu_set_qos_ul_pdu_set_handling_info text,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.chg_decs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    chg_id text NOT NULL,
    metering_method text,
    offline boolean,
    online boolean,
    sdf_handl boolean,
    rating_group bigint,
    reporting_level text,
    service_id bigint,
    sponsor_id text,
    app_svc_prov_id text,
    af_charging_identifier bigint,
    af_charg_id text,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.charging_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    primary_chf_address text NOT NULL,
    secondary_chf_address text,
    primary_chf_set_id text,
    primary_chf_instance_id text,
    secondary_chf_set_id text,
    secondary_chf_instance_id text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.traff_cont_decs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    tc_id text NOT NULL,
    l4s_ind text,
    flow_status text,
    redirect_info_set boolean NOT NULL DEFAULT false,
    redirect_info_redirect_enabled boolean,
    redirect_info_redirect_address_type text,
    redirect_info_redirect_server_address text,
    add_redirect_info_set boolean NOT NULL DEFAULT false,
    mute_notif boolean,
    traffic_steering_pol_id_dl text,
    traffic_steering_pol_id_ul text,
    metadata text,
    route_to_locs_set boolean NOT NULL DEFAULT false,
    max_allowed_up_lat bigint,
    eas_ip_replace_infos_set boolean NOT NULL DEFAULT false,
    traff_corre_ind boolean,
    tfc_corre_info_set boolean NOT NULL DEFAULT false,
    sim_conn_ind boolean,
    sim_conn_term bigint,
    n6_delay_ind boolean,
    up_path_chg_event_set boolean NOT NULL DEFAULT false,
    up_path_chg_event_notification_uri text,
    up_path_chg_event_notif_corre_id text,
    up_path_chg_event_dnai_chg_type text,
    up_path_chg_event_af_ack_ind boolean,
    outcome_event_set boolean NOT NULL DEFAULT false,
    outcome_event_notification_uri text,
    outcome_event_notif_corre_id text,
    sim_conn_fail_event_set boolean NOT NULL DEFAULT false,
    sim_conn_fail_event_notification_uri text,
    sim_conn_fail_event_notif_corre_id text,
    steer_fun text,
    trans_mode text,
    steer_mode_dl_set boolean NOT NULL DEFAULT false,
    steer_mode_ul_set boolean NOT NULL DEFAULT false,
    mul_acc_ctrl text,
    cand_dnai_ind boolean,
    dat_end_mark_ind boolean,
    dat_burst_size_ind boolean,
    timeto_next_burst_ind boolean,
    payload_hdr_req_set boolean NOT NULL DEFAULT false,
    on_path_n6_sig_info_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.add_redirect_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traff_cont_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    redirect_enabled boolean,
    redirect_address_type text,
    redirect_server_address text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.route_to_locs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traff_cont_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnai text NOT NULL,
    route_info_set boolean NOT NULL DEFAULT false,
    route_info_ipv4_addr text,
    route_info_ipv6_addr text,
    route_info_port_number bigint,
    route_prof_id text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.eas_ip_replace_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traff_cont_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    source_set boolean NOT NULL DEFAULT false,
    target_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.source (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.eas_ip_replace_infos(id) ON DELETE CASCADE,
    ip_set boolean NOT NULL DEFAULT false,
    ip_ipv4_addr text,
    ip_ipv6_addr text,
    ip_ipv6_prefix text,
    port bigint NOT NULL,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.target (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.eas_ip_replace_infos(id) ON DELETE CASCADE,
    ip_set boolean NOT NULL DEFAULT false,
    ip_ipv4_addr text,
    ip_ipv6_addr text,
    ip_ipv6_prefix text,
    port bigint NOT NULL,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.tfc_corre_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traff_cont_decs(id) ON DELETE CASCADE,
    corr_type text,
    tfc_corr_id text,
    com_eas_ipv4_addr text,
    com_eas_ipv6_addr text,
    fqdn_range_set boolean NOT NULL DEFAULT false,
    notif_uri text,
    notif_corr_id text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.fqdn_range (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.tfc_corre_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    regex text,
    string_matching_rule_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.string_matching_rule (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.fqdn_range(id) ON DELETE CASCADE,
    string_matching_conditions_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.string_matching_conditions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.string_matching_rule(id) ON DELETE CASCADE,
    position integer NOT NULL,
    matching_string text,
    matching_operator text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.steer_mode_dl (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traff_cont_decs(id) ON DELETE CASCADE,
    steer_mode_value text NOT NULL,
    active text CHECK (active IN ('3GPP_ACCESS', 'NON_3GPP_ACCESS')),
    standby text,
    n3g_load bigint,
    prio_acc text CHECK (prio_acc IN ('3GPP_ACCESS', 'NON_3GPP_ACCESS')),
    thres_value_set boolean NOT NULL DEFAULT false,
    thres_value_rtt_thres bigint,
    thres_value_plr_thres bigint,
    steer_mode_ind text,
    primary_ text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.steer_mode_ul (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traff_cont_decs(id) ON DELETE CASCADE,
    steer_mode_value text NOT NULL,
    active text CHECK (active IN ('3GPP_ACCESS', 'NON_3GPP_ACCESS')),
    standby text,
    n3g_load bigint,
    prio_acc text CHECK (prio_acc IN ('3GPP_ACCESS', 'NON_3GPP_ACCESS')),
    thres_value_set boolean NOT NULL DEFAULT false,
    thres_value_rtt_thres bigint,
    thres_value_plr_thres bigint,
    steer_mode_ind text,
    primary_ text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.payload_hdr_req (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traff_cont_decs(id) ON DELETE CASCADE,
    h_detection_reference text NOT NULL,
    h_detection_supp_info text,
    notif_uri text,
    notif_id text,
    sp_val_set boolean NOT NULL DEFAULT false,
    temp_vals_set boolean NOT NULL DEFAULT false,
    h_hndlg_ul_set boolean NOT NULL DEFAULT false,
    h_hndlg_dl_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.sp_val (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.payload_hdr_req(id) ON DELETE CASCADE,
    presence_info_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.presence_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sp_val(id) ON DELETE CASCADE,
    key text NOT NULL,
    pra_id text,
    additional_pra_id text,
    presence_state text,
    tracking_area_list_set boolean NOT NULL DEFAULT false,
    ecgi_list_set boolean NOT NULL DEFAULT false,
    ncgi_list_set boolean NOT NULL DEFAULT false,
    global_ran_node_id_list_set boolean NOT NULL DEFAULT false,
    globale_nb_id_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.tracking_area (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.presence_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    tac text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ecgi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.presence_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    eutra_cell_id text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ncgi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.presence_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    nr_cell_id text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.global_ran_node_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.presence_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    n3_iwf_id text,
    g_nb_id_set boolean NOT NULL DEFAULT false,
    g_nb_id_bit_length bigint,
    g_nb_id_gnb_value text,
    nge_nb_id text,
    wagf_id text,
    tngf_id text,
    nid text,
    e_nb_id text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.globale_nb_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.presence_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    n3_iwf_id text,
    g_nb_id_set boolean NOT NULL DEFAULT false,
    g_nb_id_bit_length bigint,
    g_nb_id_gnb_value text,
    nge_nb_id text,
    wagf_id text,
    tngf_id text,
    nid text,
    e_nb_id text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.temp_vals (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.payload_hdr_req(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start_time text,
    stop_time text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.h_hndlg_ul (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.payload_hdr_req(id) ON DELETE CASCADE,
    position integer NOT NULL,
    h_hndlg_ctrl_ref text,
    h_hndlg_action_set boolean NOT NULL DEFAULT false,
    h_info text,
    h_val text,
    h_hndlg_cond text,
    h_hndlg_rep_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.h_hndlg_action (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.h_hndlg_ul(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.h_hndlg_rep (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.h_hndlg_ul(id) ON DELETE CASCADE,
    notif_flag boolean,
    rep_sugg_info_set boolean NOT NULL DEFAULT false,
    rep_sugg_info_reporting_urgency text,
    rep_sugg_info_reporting_time_info bigint,
    one_time_ind boolean,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.h_hndlg_dl (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.payload_hdr_req(id) ON DELETE CASCADE,
    position integer NOT NULL,
    h_hndlg_ctrl_ref text,
    h_hndlg_action_set boolean NOT NULL DEFAULT false,
    h_info text,
    h_val text,
    h_hndlg_cond text,
    h_hndlg_rep_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.h_hndlg_dl_h_hndlg_action (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.h_hndlg_dl(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.h_hndlg_dl_h_hndlg_rep (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.h_hndlg_dl(id) ON DELETE CASCADE,
    notif_flag boolean,
    rep_sugg_info_set boolean NOT NULL DEFAULT false,
    rep_sugg_info_reporting_urgency text,
    rep_sugg_info_reporting_time_info bigint,
    one_time_ind boolean,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.on_path_n6_sig_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traff_cont_decs(id) ON DELETE CASCADE,
    on_path_n6_method text NOT NULL,
    as_proxy_addr_set boolean NOT NULL DEFAULT false,
    as_proxy_addr_ipv4_addr text,
    as_proxy_addr_ipv6_addr text,
    as_proxy_addr_ipv6_prefix text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.um_decs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    um_id text NOT NULL,
    volume_threshold bigint,
    volume_threshold_uplink bigint,
    volume_threshold_downlink bigint,
    time_threshold bigint,
    monitoring_time text,
    next_vol_threshold bigint,
    next_vol_threshold_uplink bigint,
    next_vol_threshold_downlink bigint,
    next_time_threshold bigint,
    inactivity_time bigint,
    ex_usage_pcc_rule_ids_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.ex_usage_pcc_rule_ids (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.um_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.qos_chars (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    n5qi bigint NOT NULL,
    resource_type text NOT NULL,
    priority_level bigint NOT NULL,
    packet_delay_budget bigint NOT NULL,
    packet_error_rate text NOT NULL,
    averaging_window bigint,
    max_data_burst_vol bigint,
    ext_max_data_burst_vol bigint,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.qos_mon_decs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    qm_id text NOT NULL,
    qos_mon_param_type text,
    req_qos_mon_params_set boolean NOT NULL DEFAULT false,
    rep_freqs_set boolean NOT NULL DEFAULT false,
    rep_thresh_dl bigint,
    rep_thresh_ul bigint,
    rep_thresh_rp bigint,
    con_thresh_dl bigint,
    con_thresh_ul bigint,
    wait_time bigint,
    rep_period bigint,
    notify_uri text,
    notify_corre_id text,
    direct_notif_ind boolean,
    avrg_wndw bigint,
    rep_thresh_dat_rate_ul text,
    rep_thresh_dat_rate_dl text,
    avl_bitrate_ul_thrs_set boolean NOT NULL DEFAULT false,
    avl_bitrate_dl_thrs_set boolean NOT NULL DEFAULT false,
    data_coll_app_id text,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.req_qos_mon_params (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.qos_mon_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.qos_mon_decs_rep_freqs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.qos_mon_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.avl_bitrate_ul_thrs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.qos_mon_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.avl_bitrate_dl_thrs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.qos_mon_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.conds (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    cond_id text NOT NULL,
    activation_time text,
    deactivation_time text,
    access_type text CHECK (access_type IN ('3GPP_ACCESS', 'NON_3GPP_ACCESS')),
    rat_type text CHECK (rat_type IN ('NR', 'EUTRA', 'WLAN', 'VIRTUAL', 'NBIOT', 'WIRELINE', 'WIRELINE_CABLE', 'WIRELINE_BBF', 'LTE-M', 'NR_U', 'EUTRA_U', 'TRUSTED_N3GA', 'TRUSTED_WLAN', 'UTRA', 'GERA', 'NR_LEO', 'NR_MEO', 'NR_GEO', 'NR_OTHER_SAT', 'NR_REDCAP', 'WB_E_UTRAN_LEO', 'WB_E_UTRAN_MEO', 'WB_E_UTRAN_GEO', 'WB_E_UTRAN_OTHERSAT', 'NB_IOT_LEO', 'NB_IOT_MEO', 'NB_IOT_GEO', 'NB_IOT_OTHERSAT', 'LTE_M_LEO', 'LTE_M_MEO', 'LTE_M_GEO', 'LTE_M_OTHERSAT', 'NR_EREDCAP', '{''HSPA_EVOLUTION        - type'': ''string''}')),
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.policy_ctrl_req_triggers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.last_req_rule_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    position integer NOT NULL,
    ref_pcc_rule_ids_set boolean NOT NULL DEFAULT false,
    req_data_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ref_pcc_rule_ids (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.last_req_rule_data(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.req_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.last_req_rule_data(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.last_req_usage_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    ref_um_ids_set boolean NOT NULL DEFAULT false,
    all_um_ids boolean,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.ref_um_ids (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.last_req_usage_data(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.pra_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    pra_id text,
    additional_pra_id text,
    presence_state text,
    tracking_area_list_set boolean NOT NULL DEFAULT false,
    ecgi_list_set boolean NOT NULL DEFAULT false,
    ncgi_list_set boolean NOT NULL DEFAULT false,
    global_ran_node_id_list_set boolean NOT NULL DEFAULT false,
    globale_nb_id_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.pra_infos_tracking_area (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pra_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    tac text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.pra_infos_ecgi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pra_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    eutra_cell_id text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.pra_infos_ncgi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pra_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    nr_cell_id text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.pra_infos_global_ran_node_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pra_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    n3_iwf_id text,
    g_nb_id_set boolean NOT NULL DEFAULT false,
    g_nb_id_bit_length bigint,
    g_nb_id_gnb_value text,
    nge_nb_id text,
    wagf_id text,
    tngf_id text,
    nid text,
    e_nb_id text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.pra_infos_globale_nb_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pra_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    n3_iwf_id text,
    g_nb_id_set boolean NOT NULL DEFAULT false,
    g_nb_id_bit_length bigint,
    g_nb_id_gnb_value text,
    nge_nb_id text,
    wagf_id text,
    tngf_id text,
    nid text,
    e_nb_id text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.qos_mon_cap_repo_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.tsn_port_man_cont_nwtts (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    position integer NOT NULL,
    port_man_cont text NOT NULL,
    port_num bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.vplmn_offload_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    position integer NOT NULL,
    offload_identifier text,
    vplmn_id_set boolean NOT NULL DEFAULT false,
    vplmn_id_mcc text,
    vplmn_id_mnc text,
    allowed_traffic boolean,
    ipv4_address_ranges_set boolean NOT NULL DEFAULT false,
    ipv4_addr_masks_set boolean NOT NULL DEFAULT false,
    ipv6_address_ranges_set boolean NOT NULL DEFAULT false,
    ipv6_prefix_ranges_set boolean NOT NULL DEFAULT false,
    fqdn_list_set boolean NOT NULL DEFAULT false,
    fqdn_patterns_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ipv4_address_ranges (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.vplmn_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start text NOT NULL,
    end_ text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ipv4_addr_masks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.vplmn_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ipv6_address_ranges (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.vplmn_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start text NOT NULL,
    end_ text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ipv6_prefix_ranges (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.vplmn_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start text NOT NULL,
    end_ text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.fqdn (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.vplmn_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.fqdn_patterns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.vplmn_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    regex text,
    string_matching_rule_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.fqdn_patterns_string_matching_rule (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.fqdn_patterns(id) ON DELETE CASCADE,
    string_matching_conditions_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.n_patterns_string_matching_rule_string_matching_conditions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.fqdn_patterns_string_matching_rule(id) ON DELETE CASCADE,
    position integer NOT NULL,
    matching_string text,
    matching_operator text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.loc_offload_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    position integer NOT NULL,
    offload_identifier text,
    allowed_traffic boolean,
    ipv4_address_ranges_set boolean NOT NULL DEFAULT false,
    ipv4_addr_masks_set boolean NOT NULL DEFAULT false,
    ipv6_address_ranges_set boolean NOT NULL DEFAULT false,
    ipv6_prefix_ranges_set boolean NOT NULL DEFAULT false,
    fqdn_list_set boolean NOT NULL DEFAULT false,
    fqdn_patterns_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.loc_offload_infos_ipv4_address_ranges (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.loc_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start text NOT NULL,
    end_ text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.loc_offload_infos_ipv4_addr_masks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.loc_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.loc_offload_infos_ipv6_address_ranges (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.loc_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start text NOT NULL,
    end_ text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.loc_offload_infos_ipv6_prefix_ranges (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.loc_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start text NOT NULL,
    end_ text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.loc_offload_infos_fqdn (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.loc_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.loc_offload_infos_fqdn_patterns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.loc_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    regex text,
    string_matching_rule_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.loc_offload_infos_fqdn_patterns_string_matching_rule (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.loc_offload_infos_fqdn_patterns(id) ON DELETE CASCADE,
    string_matching_conditions_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.atterns_string_matching_rule_string_matching_conditions_2 (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.loc_offload_infos_fqdn_patterns_string_matching_rule(id) ON DELETE CASCADE,
    position integer NOT NULL,
    matching_string text,
    matching_operator text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.vplmn_dl_ambr (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    vplmn_id_set boolean NOT NULL DEFAULT false,
    vplmn_id_mcc text,
    vplmn_id_mnc text,
    session_dl_ambr text NOT NULL,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.v2x_pc5_qos_flows (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    pqi bigint NOT NULL,
    gfbr_bps bigint,
    mfbr_bps bigint,
    range_m bigint CHECK (range_m IN (50, 80, 180, 200, 350, 400, 500, 700, 1000)),
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.dnn_policy_decisions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnn text NOT NULL,
    sm_policy_decision_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.dnn_policy_decisions_sm_policy_decision (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions(id) ON DELETE CASCADE,
    pcc_rules_set boolean NOT NULL DEFAULT false,
    qos_decs_set boolean NOT NULL DEFAULT false,
    chg_decs_set boolean NOT NULL DEFAULT false,
    traff_cont_decs_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    flow_infos_set boolean NOT NULL DEFAULT false,
    app_id text,
    app_descriptor text,
    cont_ver bigint,
    proto_desc_dl_set boolean NOT NULL DEFAULT false,
    proto_desc_ul_set boolean NOT NULL DEFAULT false,
    pcc_rule_id text NOT NULL,
    precedence bigint,
    af_sig_protocol text,
    app_reloc boolean,
    eas_redis_ind boolean,
    ref_qos_data_set boolean NOT NULL DEFAULT false,
    ref_alt_qos_params_set boolean NOT NULL DEFAULT false,
    ref_tc_data_set boolean NOT NULL DEFAULT false,
    ref_chg_data_set boolean NOT NULL DEFAULT false,
    ref_chg_n3g_data_set boolean NOT NULL DEFAULT false,
    ref_um_data_set boolean NOT NULL DEFAULT false,
    ref_um_n3g_data_set boolean NOT NULL DEFAULT false,
    ref_cond_data text,
    ref_qos_mon_set boolean NOT NULL DEFAULT false,
    addr_preser_ind boolean,
    tscai_input_dl_set boolean NOT NULL DEFAULT false,
    tscai_input_ul_set boolean NOT NULL DEFAULT false,
    tscai_time_dom bigint,
    cap_bat_adaptation boolean,
    dd_notif_ctrl_set boolean NOT NULL DEFAULT false,
    dd_notif_ctrl2_set boolean NOT NULL DEFAULT false,
    dis_ue_notif boolean,
    pack_filt_all_prec bigint,
    nsc_supp_feats_set boolean NOT NULL DEFAULT false,
    call_info_set boolean NOT NULL DEFAULT false,
    traff_para_data_set boolean NOT NULL DEFAULT false,
    multi_modal_id text,
    exp_tran_ind boolean,
    ul_br_rec_ind boolean,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.n_policy_decisions_sm_policy_decision_pcc_rules_flow_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    flow_description text,
    eth_flow_description_set boolean NOT NULL DEFAULT false,
    pack_filt_id text,
    packet_filter_usage boolean,
    tos_traffic_class text,
    spi text,
    flow_label text,
    flow_direction text,
    mpx_media_ul_infos_set boolean NOT NULL DEFAULT false,
    mpx_media_dl_infos_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.policy_decision_pcc_rules_flow_infos_eth_flow_description (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.n_policy_decisions_sm_policy_decision_pcc_rules_flow_infos(id) ON DELETE CASCADE,
    dest_mac_addr text,
    eth_type text NOT NULL,
    f_desc text,
    f_dir text,
    source_mac_addr text,
    vlan_tags_set boolean NOT NULL DEFAULT false,
    src_mac_addr_end text,
    dest_mac_addr_end text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.cision_pcc_rules_flow_infos_eth_flow_description_vlan_tags (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_decision_pcc_rules_flow_infos_eth_flow_description(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.sm_policy_decision_pcc_rules_flow_infos_mpx_media_ul_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.n_policy_decisions_sm_policy_decision_pcc_rules_flow_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    ssrc_id bigint,
    payload_type bigint,
    identification_tag text,
    rtp_sdes_hdr_ext_id bigint,
    rtcp_packet_type bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.sm_policy_decision_pcc_rules_flow_infos_mpx_media_dl_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.n_policy_decisions_sm_policy_decision_pcc_rules_flow_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    ssrc_id bigint,
    payload_type bigint,
    identification_tag text,
    rtp_sdes_hdr_ext_id bigint,
    rtcp_packet_type bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.olicy_decisions_sm_policy_decision_pcc_rules_proto_desc_dl (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    transport_proto text,
    rtp_header_ext_info_set boolean NOT NULL DEFAULT false,
    add_rtp_header_ext_info_set boolean NOT NULL DEFAULT false,
    rtp_payload_info_list_set boolean NOT NULL DEFAULT false,
    mri_transfer_info text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.olicy_decision_pcc_rules_proto_desc_dl_rtp_header_ext_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.olicy_decisions_sm_policy_decision_pcc_rules_proto_desc_dl(id) ON DELETE CASCADE,
    rtp_header_ext_type text,
    rtp_header_ext_id bigint,
    long_format boolean,
    pdu_set_size_active boolean,
    pdu_set_pdu_count_active boolean,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.y_decision_pcc_rules_proto_desc_dl_add_rtp_header_ext_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.olicy_decisions_sm_policy_decision_pcc_rules_proto_desc_dl(id) ON DELETE CASCADE,
    position integer NOT NULL,
    rtp_header_ext_type text,
    rtp_header_ext_id bigint,
    long_format boolean,
    pdu_set_size_active boolean,
    pdu_set_pdu_count_active boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.m_policy_decision_pcc_rules_proto_desc_dl_rtp_payload_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.olicy_decisions_sm_policy_decision_pcc_rules_proto_desc_dl(id) ON DELETE CASCADE,
    position integer NOT NULL,
    rtp_payload_type_list_set boolean NOT NULL DEFAULT false,
    rtp_payload_format text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.pcc_rules_proto_desc_dl_rtp_payload_info_rtp_payload_type (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.m_policy_decision_pcc_rules_proto_desc_dl_rtp_payload_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.olicy_decisions_sm_policy_decision_pcc_rules_proto_desc_ul (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    transport_proto text,
    rtp_header_ext_info_set boolean NOT NULL DEFAULT false,
    add_rtp_header_ext_info_set boolean NOT NULL DEFAULT false,
    rtp_payload_info_list_set boolean NOT NULL DEFAULT false,
    mri_transfer_info text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.olicy_decision_pcc_rules_proto_desc_ul_rtp_header_ext_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.olicy_decisions_sm_policy_decision_pcc_rules_proto_desc_ul(id) ON DELETE CASCADE,
    rtp_header_ext_type text,
    rtp_header_ext_id bigint,
    long_format boolean,
    pdu_set_size_active boolean,
    pdu_set_pdu_count_active boolean,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.y_decision_pcc_rules_proto_desc_ul_add_rtp_header_ext_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.olicy_decisions_sm_policy_decision_pcc_rules_proto_desc_ul(id) ON DELETE CASCADE,
    position integer NOT NULL,
    rtp_header_ext_type text,
    rtp_header_ext_id bigint,
    long_format boolean,
    pdu_set_size_active boolean,
    pdu_set_pdu_count_active boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.m_policy_decision_pcc_rules_proto_desc_ul_rtp_payload_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.olicy_decisions_sm_policy_decision_pcc_rules_proto_desc_ul(id) ON DELETE CASCADE,
    position integer NOT NULL,
    rtp_payload_type_list_set boolean NOT NULL DEFAULT false,
    rtp_payload_format text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.pcc_rules_proto_desc_ul_rtp_payload_info_rtp_payload_type (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.m_policy_decision_pcc_rules_proto_desc_ul_rtp_payload_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.policy_decisions_sm_policy_decision_pcc_rules_ref_qos_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.decisions_sm_policy_decision_pcc_rules_ref_alt_qos_params (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.policy_decisions_sm_policy_decision_pcc_rules_ref_tc_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.policy_decisions_sm_policy_decision_pcc_rules_ref_chg_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.cy_decisions_sm_policy_decision_pcc_rules_ref_chg_n3g_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.policy_decisions_sm_policy_decision_pcc_rules_ref_um_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.icy_decisions_sm_policy_decision_pcc_rules_ref_um_n3g_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.policy_decisions_sm_policy_decision_pcc_rules_ref_qos_mon (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.licy_decisions_sm_policy_decision_pcc_rules_tscai_input_dl (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    periodicity bigint,
    burst_arrival_time text,
    sur_time_in_num_msg bigint,
    sur_time_in_time bigint,
    burst_arrival_time_wnd_set boolean NOT NULL DEFAULT false,
    burst_arrival_time_wnd_start_time text,
    burst_arrival_time_wnd_stop_time text,
    periodicity_range_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.policy_decision_pcc_rules_tscai_input_dl_periodicity_range (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.licy_decisions_sm_policy_decision_pcc_rules_tscai_input_dl(id) ON DELETE CASCADE,
    lower_bound bigint,
    upper_bound bigint,
    periodic_vals_set boolean NOT NULL DEFAULT false,
    add_periodic_vals_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.n_pcc_rules_tscai_input_dl_periodicity_range_periodic_vals (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_decision_pcc_rules_tscai_input_dl_periodicity_range(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.c_rules_tscai_input_dl_periodicity_range_add_periodic_vals (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_decision_pcc_rules_tscai_input_dl_periodicity_range(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.licy_decisions_sm_policy_decision_pcc_rules_tscai_input_ul (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    periodicity bigint,
    burst_arrival_time text,
    sur_time_in_num_msg bigint,
    sur_time_in_time bigint,
    burst_arrival_time_wnd_set boolean NOT NULL DEFAULT false,
    burst_arrival_time_wnd_start_time text,
    burst_arrival_time_wnd_stop_time text,
    periodicity_range_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.policy_decision_pcc_rules_tscai_input_ul_periodicity_range (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.licy_decisions_sm_policy_decision_pcc_rules_tscai_input_ul(id) ON DELETE CASCADE,
    lower_bound bigint,
    upper_bound bigint,
    periodic_vals_set boolean NOT NULL DEFAULT false,
    add_periodic_vals_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.n_pcc_rules_tscai_input_ul_periodicity_range_periodic_vals (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_decision_pcc_rules_tscai_input_ul_periodicity_range(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.c_rules_tscai_input_ul_periodicity_range_add_periodic_vals (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_decision_pcc_rules_tscai_input_ul_periodicity_range(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.olicy_decisions_sm_policy_decision_pcc_rules_dd_notif_ctrl (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    notif_ctrl_inds_set boolean NOT NULL DEFAULT false,
    types_of_notif_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.sm_policy_decision_pcc_rules_dd_notif_ctrl_notif_ctrl_inds (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.olicy_decisions_sm_policy_decision_pcc_rules_dd_notif_ctrl(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.sm_policy_decision_pcc_rules_dd_notif_ctrl_types_of_notif (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.olicy_decisions_sm_policy_decision_pcc_rules_dd_notif_ctrl(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.licy_decisions_sm_policy_decision_pcc_rules_dd_notif_ctrl2 (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    notif_ctrl_inds_set boolean NOT NULL DEFAULT false,
    types_of_notif_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.m_policy_decision_pcc_rules_dd_notif_ctrl2_notif_ctrl_inds (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.licy_decisions_sm_policy_decision_pcc_rules_dd_notif_ctrl2(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.sm_policy_decision_pcc_rules_dd_notif_ctrl2_types_of_notif (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.licy_decisions_sm_policy_decision_pcc_rules_dd_notif_ctrl2(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.licy_decisions_sm_policy_decision_pcc_rules_nsc_supp_feats (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.nn_policy_decisions_sm_policy_decision_pcc_rules_call_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    calling_party_addrs_set boolean NOT NULL DEFAULT false,
    callee_info_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.sm_policy_decision_pcc_rules_call_info_calling_party_addrs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.nn_policy_decisions_sm_policy_decision_pcc_rules_call_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.cisions_sm_policy_decision_pcc_rules_call_info_callee_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.nn_policy_decisions_sm_policy_decision_pcc_rules_call_info(id) ON DELETE CASCADE,
    called_party_addr text,
    request_party_addrs_set boolean NOT NULL DEFAULT false,
    called_assert_ids_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.cision_pcc_rules_call_info_callee_info_request_party_addrs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.cisions_sm_policy_decision_pcc_rules_call_info_callee_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.decision_pcc_rules_call_info_callee_info_called_assert_ids (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.cisions_sm_policy_decision_pcc_rules_call_info_callee_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.icy_decisions_sm_policy_decision_pcc_rules_traff_para_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    period_ul bigint,
    period_dl bigint,
    req_traffic_paras_set boolean NOT NULL DEFAULT false,
    rep_freqs_set boolean NOT NULL DEFAULT false,
    dl_n6_jitter_thr bigint,
    rep_period bigint,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.olicy_decision_pcc_rules_traff_para_data_req_traffic_paras (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.icy_decisions_sm_policy_decision_pcc_rules_traff_para_data(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ons_sm_policy_decision_pcc_rules_traff_para_data_rep_freqs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.icy_decisions_sm_policy_decision_pcc_rules_traff_para_data(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.dnn_policy_decisions_sm_policy_decision_qos_decs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    qos_id text NOT NULL,
    n5qi bigint,
    maxbr_ul text,
    maxbr_dl text,
    gbr_ul text,
    gbr_dl text,
    arp_set boolean NOT NULL DEFAULT false,
    arp_priority_level bigint,
    arp_preempt_cap text,
    arp_preempt_vuln text,
    qnc boolean,
    priority_level bigint,
    aver_window bigint,
    max_data_burst_vol bigint,
    reflective_qos boolean,
    sharing_key_dl text,
    sharing_key_ul text,
    max_packet_loss_rate_dl bigint,
    max_packet_loss_rate_ul bigint,
    def_qos_flow_indication boolean,
    ext_max_data_burst_vol bigint,
    packet_delay_budget bigint,
    packet_error_rate text,
    pdu_set_qos_dl_set boolean NOT NULL DEFAULT false,
    pdu_set_qos_dl_pdu_set_delay_budget bigint,
    pdu_set_qos_dl_pdu_set_err_rate text,
    pdu_set_qos_dl_pdu_set_handling_info text,
    pdu_set_qos_ul_set boolean NOT NULL DEFAULT false,
    pdu_set_qos_ul_pdu_set_delay_budget bigint,
    pdu_set_qos_ul_pdu_set_err_rate text,
    pdu_set_qos_ul_pdu_set_handling_info text,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.dnn_policy_decisions_sm_policy_decision_chg_decs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    chg_id text NOT NULL,
    metering_method text,
    offline boolean,
    online boolean,
    sdf_handl boolean,
    rating_group bigint,
    reporting_level text,
    service_id bigint,
    sponsor_id text,
    app_svc_prov_id text,
    af_charging_identifier bigint,
    af_charg_id text,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.dnn_policy_decisions_sm_policy_decision_traff_cont_decs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    tc_id text NOT NULL,
    l4s_ind text,
    flow_status text,
    redirect_info_set boolean NOT NULL DEFAULT false,
    redirect_info_redirect_enabled boolean,
    redirect_info_redirect_address_type text,
    redirect_info_redirect_server_address text,
    add_redirect_info_set boolean NOT NULL DEFAULT false,
    mute_notif boolean,
    traffic_steering_pol_id_dl text,
    traffic_steering_pol_id_ul text,
    metadata text,
    route_to_locs_set boolean NOT NULL DEFAULT false,
    max_allowed_up_lat bigint,
    eas_ip_replace_infos_set boolean NOT NULL DEFAULT false,
    traff_corre_ind boolean,
    tfc_corre_info_set boolean NOT NULL DEFAULT false,
    sim_conn_ind boolean,
    sim_conn_term bigint,
    n6_delay_ind boolean,
    up_path_chg_event_set boolean NOT NULL DEFAULT false,
    up_path_chg_event_notification_uri text,
    up_path_chg_event_notif_corre_id text,
    up_path_chg_event_dnai_chg_type text,
    up_path_chg_event_af_ack_ind boolean,
    outcome_event_set boolean NOT NULL DEFAULT false,
    outcome_event_notification_uri text,
    outcome_event_notif_corre_id text,
    sim_conn_fail_event_set boolean NOT NULL DEFAULT false,
    sim_conn_fail_event_notification_uri text,
    sim_conn_fail_event_notif_corre_id text,
    steer_fun text,
    trans_mode text,
    steer_mode_dl_set boolean NOT NULL DEFAULT false,
    steer_mode_ul_set boolean NOT NULL DEFAULT false,
    mul_acc_ctrl text,
    cand_dnai_ind boolean,
    dat_end_mark_ind boolean,
    dat_burst_size_ind boolean,
    timeto_next_burst_ind boolean,
    payload_hdr_req_set boolean NOT NULL DEFAULT false,
    on_path_n6_sig_info_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.sions_sm_policy_decision_traff_cont_decs_add_redirect_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_traff_cont_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    redirect_enabled boolean,
    redirect_address_type text,
    redirect_server_address text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.decisions_sm_policy_decision_traff_cont_decs_route_to_locs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_traff_cont_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnai text NOT NULL,
    route_info_set boolean NOT NULL DEFAULT false,
    route_info_ipv4_addr text,
    route_info_ipv6_addr text,
    route_info_port_number bigint,
    route_prof_id text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ns_sm_policy_decision_traff_cont_decs_eas_ip_replace_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_traff_cont_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    source_set boolean NOT NULL DEFAULT false,
    target_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.olicy_decision_traff_cont_decs_eas_ip_replace_infos_source (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.ns_sm_policy_decision_traff_cont_decs_eas_ip_replace_infos(id) ON DELETE CASCADE,
    ip_set boolean NOT NULL DEFAULT false,
    ip_ipv4_addr text,
    ip_ipv6_addr text,
    ip_ipv6_prefix text,
    port bigint NOT NULL,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.olicy_decision_traff_cont_decs_eas_ip_replace_infos_target (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.ns_sm_policy_decision_traff_cont_decs_eas_ip_replace_infos(id) ON DELETE CASCADE,
    ip_set boolean NOT NULL DEFAULT false,
    ip_ipv4_addr text,
    ip_ipv6_addr text,
    ip_ipv6_prefix text,
    port bigint NOT NULL,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.ecisions_sm_policy_decision_traff_cont_decs_tfc_corre_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_traff_cont_decs(id) ON DELETE CASCADE,
    corr_type text,
    tfc_corr_id text,
    com_eas_ipv4_addr text,
    com_eas_ipv6_addr text,
    fqdn_range_set boolean NOT NULL DEFAULT false,
    notif_uri text,
    notif_corr_id text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.policy_decision_traff_cont_decs_tfc_corre_info_fqdn_range (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.ecisions_sm_policy_decision_traff_cont_decs_tfc_corre_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    regex text,
    string_matching_rule_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.f_cont_decs_tfc_corre_info_fqdn_range_string_matching_rule (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_decision_traff_cont_decs_tfc_corre_info_fqdn_range(id) ON DELETE CASCADE,
    string_matching_conditions_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.fqdn_range_string_matching_rule_string_matching_conditions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.f_cont_decs_tfc_corre_info_fqdn_range_string_matching_rule(id) ON DELETE CASCADE,
    position integer NOT NULL,
    matching_string text,
    matching_operator text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.decisions_sm_policy_decision_traff_cont_decs_steer_mode_dl (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_traff_cont_decs(id) ON DELETE CASCADE,
    steer_mode_value text NOT NULL,
    active text CHECK (active IN ('3GPP_ACCESS', 'NON_3GPP_ACCESS')),
    standby text,
    n3g_load bigint,
    prio_acc text CHECK (prio_acc IN ('3GPP_ACCESS', 'NON_3GPP_ACCESS')),
    thres_value_set boolean NOT NULL DEFAULT false,
    thres_value_rtt_thres bigint,
    thres_value_plr_thres bigint,
    steer_mode_ind text,
    primary_ text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.decisions_sm_policy_decision_traff_cont_decs_steer_mode_ul (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_traff_cont_decs(id) ON DELETE CASCADE,
    steer_mode_value text NOT NULL,
    active text CHECK (active IN ('3GPP_ACCESS', 'NON_3GPP_ACCESS')),
    standby text,
    n3g_load bigint,
    prio_acc text CHECK (prio_acc IN ('3GPP_ACCESS', 'NON_3GPP_ACCESS')),
    thres_value_set boolean NOT NULL DEFAULT false,
    thres_value_rtt_thres bigint,
    thres_value_plr_thres bigint,
    steer_mode_ind text,
    primary_ text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.cisions_sm_policy_decision_traff_cont_decs_payload_hdr_req (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_traff_cont_decs(id) ON DELETE CASCADE,
    h_detection_reference text NOT NULL,
    h_detection_supp_info text,
    notif_uri text,
    notif_id text,
    sp_val_set boolean NOT NULL DEFAULT false,
    temp_vals_set boolean NOT NULL DEFAULT false,
    h_hndlg_ul_set boolean NOT NULL DEFAULT false,
    h_hndlg_dl_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.sm_policy_decision_traff_cont_decs_payload_hdr_req_sp_val (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.cisions_sm_policy_decision_traff_cont_decs_payload_hdr_req(id) ON DELETE CASCADE,
    presence_info_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.ision_traff_cont_decs_payload_hdr_req_sp_val_presence_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision_traff_cont_decs_payload_hdr_req_sp_val(id) ON DELETE CASCADE,
    key text NOT NULL,
    pra_id text,
    additional_pra_id text,
    presence_state text,
    tracking_area_list_set boolean NOT NULL DEFAULT false,
    ecgi_list_set boolean NOT NULL DEFAULT false,
    ncgi_list_set boolean NOT NULL DEFAULT false,
    global_ran_node_id_list_set boolean NOT NULL DEFAULT false,
    globale_nb_id_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.nt_decs_payload_hdr_req_sp_val_presence_info_tracking_area (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.ision_traff_cont_decs_payload_hdr_req_sp_val_presence_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    tac text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.traff_cont_decs_payload_hdr_req_sp_val_presence_info_ecgi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.ision_traff_cont_decs_payload_hdr_req_sp_val_presence_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    eutra_cell_id text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.traff_cont_decs_payload_hdr_req_sp_val_presence_info_ncgi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.ision_traff_cont_decs_payload_hdr_req_sp_val_presence_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    nr_cell_id text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.cs_payload_hdr_req_sp_val_presence_info_global_ran_node_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.ision_traff_cont_decs_payload_hdr_req_sp_val_presence_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    n3_iwf_id text,
    g_nb_id_set boolean NOT NULL DEFAULT false,
    g_nb_id_bit_length bigint,
    g_nb_id_gnb_value text,
    nge_nb_id text,
    wagf_id text,
    tngf_id text,
    nid text,
    e_nb_id text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.nt_decs_payload_hdr_req_sp_val_presence_info_globale_nb_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.ision_traff_cont_decs_payload_hdr_req_sp_val_presence_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    n3_iwf_id text,
    g_nb_id_set boolean NOT NULL DEFAULT false,
    g_nb_id_bit_length bigint,
    g_nb_id_gnb_value text,
    nge_nb_id text,
    wagf_id text,
    tngf_id text,
    nid text,
    e_nb_id text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.policy_decision_traff_cont_decs_payload_hdr_req_temp_vals (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.cisions_sm_policy_decision_traff_cont_decs_payload_hdr_req(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start_time text,
    stop_time text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.policy_decision_traff_cont_decs_payload_hdr_req_h_hndlg_ul (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.cisions_sm_policy_decision_traff_cont_decs_payload_hdr_req(id) ON DELETE CASCADE,
    position integer NOT NULL,
    h_hndlg_ctrl_ref text,
    h_hndlg_action_set boolean NOT NULL DEFAULT false,
    h_info text,
    h_val text,
    h_hndlg_cond text,
    h_hndlg_rep_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.traff_cont_decs_payload_hdr_req_h_hndlg_ul_h_hndlg_action (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_decision_traff_cont_decs_payload_hdr_req_h_hndlg_ul(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ion_traff_cont_decs_payload_hdr_req_h_hndlg_ul_h_hndlg_rep (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_decision_traff_cont_decs_payload_hdr_req_h_hndlg_ul(id) ON DELETE CASCADE,
    notif_flag boolean,
    rep_sugg_info_set boolean NOT NULL DEFAULT false,
    rep_sugg_info_reporting_urgency text,
    rep_sugg_info_reporting_time_info bigint,
    one_time_ind boolean,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.policy_decision_traff_cont_decs_payload_hdr_req_h_hndlg_dl (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.cisions_sm_policy_decision_traff_cont_decs_payload_hdr_req(id) ON DELETE CASCADE,
    position integer NOT NULL,
    h_hndlg_ctrl_ref text,
    h_hndlg_action_set boolean NOT NULL DEFAULT false,
    h_info text,
    h_val text,
    h_hndlg_cond text,
    h_hndlg_rep_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.traff_cont_decs_payload_hdr_req_h_hndlg_dl_h_hndlg_action (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_decision_traff_cont_decs_payload_hdr_req_h_hndlg_dl(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ion_traff_cont_decs_payload_hdr_req_h_hndlg_dl_h_hndlg_rep (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_decision_traff_cont_decs_payload_hdr_req_h_hndlg_dl(id) ON DELETE CASCADE,
    notif_flag boolean,
    rep_sugg_info_set boolean NOT NULL DEFAULT false,
    rep_sugg_info_reporting_urgency text,
    rep_sugg_info_reporting_time_info bigint,
    one_time_ind boolean,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.ons_sm_policy_decision_traff_cont_decs_on_path_n6_sig_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_traff_cont_decs(id) ON DELETE CASCADE,
    on_path_n6_method text NOT NULL,
    as_proxy_addr_set boolean NOT NULL DEFAULT false,
    as_proxy_addr_ipv4_addr text,
    as_proxy_addr_ipv6_addr text,
    as_proxy_addr_ipv6_prefix text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.traffic_influence_policies (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnn text NOT NULL,
    s_nssai_set boolean NOT NULL DEFAULT false,
    s_nssai_sst bigint,
    s_nssai_sd text,
    dnais_set boolean NOT NULL DEFAULT false,
    precedence bigint,
    qos_data_set boolean NOT NULL DEFAULT false,
    charging_data_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.dnais (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traffic_influence_policies(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.qos_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traffic_influence_policies(id) ON DELETE CASCADE,
    n5qi bigint,
    maxbr_ul text,
    maxbr_dl text,
    gbr_ul text,
    gbr_dl text,
    arp_set boolean NOT NULL DEFAULT false,
    arp_priority_level bigint,
    arp_preempt_cap text,
    arp_preempt_vuln text,
    qnc boolean,
    priority_level bigint,
    aver_window bigint,
    max_data_burst_vol bigint,
    reflective_qos boolean,
    sharing_key_dl text,
    sharing_key_ul text,
    max_packet_loss_rate_dl bigint,
    max_packet_loss_rate_ul bigint,
    def_qos_flow_indication boolean,
    ext_max_data_burst_vol bigint,
    packet_delay_budget bigint,
    packet_error_rate text,
    pdu_set_qos_dl_set boolean NOT NULL DEFAULT false,
    pdu_set_qos_dl_pdu_set_delay_budget bigint,
    pdu_set_qos_dl_pdu_set_err_rate text,
    pdu_set_qos_dl_pdu_set_handling_info text,
    pdu_set_qos_ul_set boolean NOT NULL DEFAULT false,
    pdu_set_qos_ul_pdu_set_delay_budget bigint,
    pdu_set_qos_ul_pdu_set_err_rate text,
    pdu_set_qos_ul_pdu_set_handling_info text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.charging_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traffic_influence_policies(id) ON DELETE CASCADE,
    metering_method text,
    offline boolean,
    online boolean,
    sdf_handl boolean,
    rating_group bigint,
    reporting_level text,
    service_id bigint,
    sponsor_id text,
    app_svc_prov_id text,
    af_charging_identifier bigint,
    af_charg_id text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.analytics_actions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    excep_id text NOT NULL CHECK (excep_id IN ('UNEXPECTED_UE_LOCATION', 'UNEXPECTED_LONG_LIVE_FLOW', 'UNEXPECTED_LARGE_RATE_FLOW', 'UNEXPECTED_WAKEUP', 'SUSPICION_OF_DDOS_ATTACK', 'WRONG_DESTINATION_ADDRESS', 'TOO_FREQUENT_SERVICE_ACCESS', 'UNEXPECTED_RADIO_LINK_FAILURES', 'PING_PONG_ACROSS_CELLS')),
    min_level bigint NOT NULL,
    min_confidence bigint NOT NULL,
    dnns_set boolean NOT NULL DEFAULT false,
    hold_seconds bigint NOT NULL,
    max_session_ambr_set boolean NOT NULL DEFAULT false,
    max_session_ambr_uplink text,
    max_session_ambr_downlink text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.dnns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.analytics_actions(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.media_component_policies (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    med_type text NOT NULL,
    precedence bigint,
    flow_direction text,
    qos_data_set boolean NOT NULL DEFAULT false,
    charging_data_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.media_component_policies_qos_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.media_component_policies(id) ON DELETE CASCADE,
    n5qi bigint,
    maxbr_ul text,
    maxbr_dl text,
    gbr_ul text,
    gbr_dl text,
    arp_set boolean NOT NULL DEFAULT false,
    arp_priority_level bigint,
    arp_preempt_cap text,
    arp_preempt_vuln text,
    qnc boolean,
    priority_level bigint,
    aver_window bigint,
    max_data_burst_vol bigint,
    reflective_qos boolean,
    sharing_key_dl text,
    sharing_key_ul text,
    max_packet_loss_rate_dl bigint,
    max_packet_loss_rate_ul bigint,
    def_qos_flow_indication boolean,
    ext_max_data_burst_vol bigint,
    packet_delay_budget bigint,
    packet_error_rate text,
    pdu_set_qos_dl_set boolean NOT NULL DEFAULT false,
    pdu_set_qos_dl_pdu_set_delay_budget bigint,
    pdu_set_qos_dl_pdu_set_err_rate text,
    pdu_set_qos_dl_pdu_set_handling_info text,
    pdu_set_qos_ul_set boolean NOT NULL DEFAULT false,
    pdu_set_qos_ul_pdu_set_delay_budget bigint,
    pdu_set_qos_ul_pdu_set_err_rate text,
    pdu_set_qos_ul_pdu_set_handling_info text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.media_component_policies_charging_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.media_component_policies(id) ON DELETE CASCADE,
    metering_method text,
    offline boolean,
    online boolean,
    sdf_handl boolean,
    rating_group bigint,
    reporting_level text,
    service_id bigint,
    sponsor_id text,
    app_svc_prov_id text,
    af_charging_identifier bigint,
    af_charg_id text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.qos_reference_policies (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    qos_reference text,
    precedence bigint,
    flow_direction text,
    qos_data_set boolean NOT NULL DEFAULT false,
    charging_data_set boolean NOT NULL DEFAULT false,
    charging_data_rating_group bigint,
    charging_data_online boolean,
    charging_data_metering_method text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.qos_reference_policies_qos_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.qos_reference_policies(id) ON DELETE CASCADE,
    n5qi bigint,
    gbr_ul text,
    gbr_dl text,
    maxbr_ul text,
    maxbr_dl text,
    arp_set boolean NOT NULL DEFAULT false,
    arp_priority_level bigint,
    arp_preempt_cap text,
    arp_preempt_vuln text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.background_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    utc_offset_minutes bigint,
    most_offers bigint,
    look_every_seconds bigint,
    windows_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.windows (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.background_data(id) ON DELETE CASCADE,
    position integer NOT NULL,
    from_ text NOT NULL,
    to_ text NOT NULL,
    rating_group bigint NOT NULL,
    max_volume_bytes bigint NOT NULL,
    max_bit_rate_dl text,
    max_bit_rate_ul text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.charging_facts (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    chf_base_url text,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.access_policies (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    default_rfsp bigint NOT NULL,
    sessions_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.sessions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.access_policies(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnn text NOT NULL,
    snssai_set boolean NOT NULL DEFAULT false,
    snssai_sst bigint,
    snssai_sd text,
    rfsp bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.home_plmns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.sepp_certificate_names (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.partner_networks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_set boolean NOT NULL DEFAULT false,
    plmn_mcc text,
    plmn_mnc text,
    pcf_api_root text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA pcscf;
CREATE TABLE pcscf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    advertised_ipv4 text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    told_parameters_set boolean NOT NULL DEFAULT false,
    self_base_url text NOT NULL,
    bsf_base_url text NOT NULL,
    ims_dnn text NOT NULL,
    policy_worker_threads bigint NOT NULL,
    call_without_qos boolean NOT NULL,
    gm_address text NOT NULL,
    gm_port bigint NOT NULL,
    gm_protected_server_port bigint NOT NULL,
    gm_protected_client_ports_set boolean NOT NULL DEFAULT false,
    ipsec text NOT NULL,
    ipsec_algorithms_set boolean NOT NULL DEFAULT false,
    reg_await_auth_seconds bigint NOT NULL,
    max_security_association_sets bigint NOT NULL,
    sip_core_bind_address text NOT NULL,
    sip_core_port bigint NOT NULL,
    sip_core_uri text NOT NULL,
    sip_trusted_networks_set boolean NOT NULL DEFAULT false,
    sip_max_transactions bigint NOT NULL,
    max_dialogs bigint NOT NULL,
    visited_network_id text NOT NULL,
    network_ioi text NOT NULL,
    icscfs_set boolean NOT NULL DEFAULT false,
    icscf_response_timeout_ms bigint NOT NULL,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE pcscf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcscf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcscf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcscf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE pcscf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcscf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcscf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcscf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcscf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcscf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcscf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcscf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcscf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcscf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcscf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcscf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcscf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcscf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcscf.gm_protected_client_ports (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcscf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcscf.ipsec_algorithms (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcscf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    alg text,
    ealg text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcscf.sip_trusted_networks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcscf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcscf.icscfs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcscf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA product_catalog;
CREATE TABLE product_catalog.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    db_pool_size bigint NOT NULL,
    advertised_ipv4 text NOT NULL,
    metrics_bind_address text NOT NULL,
    database_url text NOT NULL,
    max_tps numeric,
    tps_burst numeric
);

CREATE SCHEMA provisioning;
CREATE TABLE provisioning.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    advertised_ipv4 text,
    orchestration_database_url text NOT NULL,
    charging_database_url text NOT NULL,
    db_pool_size bigint NOT NULL,
    product_end_check_seconds bigint NOT NULL,
    udr_base_url text,
    serving_plmn_id text,
    authentication_set boolean NOT NULL DEFAULT false,
    authentication_method text,
    authentication_management_field text,
    authentication_initial_sqn text,
    authentication_nswo_allowed boolean,
    network_slices_set boolean NOT NULL DEFAULT false,
    network_slices_service_specification_id text,
    network_slices_mns_root text,
    network_slices_base_dn text,
    network_slices_activation_seconds bigint,
    network_profiles_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE provisioning.network_profiles (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES provisioning.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    snssais_set boolean NOT NULL DEFAULT false,
    dnn text NOT NULL,
    ue_ambr_set boolean NOT NULL DEFAULT false,
    ue_ambr_uplink text,
    ue_ambr_downlink text,
    sms_set boolean NOT NULL DEFAULT false,
    sms_mo boolean,
    sms_mt boolean,
    policy_counter text,
    local_offloading boolean,
    UNIQUE (parent_id, key)
);
CREATE TABLE provisioning.snssais (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES provisioning.network_profiles(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint NOT NULL,
    sd text,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA roaming_interconnect;
CREATE TABLE roaming_interconnect.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    self_base_url text NOT NULL,
    database_url text NOT NULL,
    max_tps numeric,
    tps_burst numeric
);

CREATE SCHEMA scp;
CREATE TABLE scp.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    advertised_ipv4 text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    self_base_url text,
    oauth2_required boolean,
    fqdn text NOT NULL,
    relay_threads bigint NOT NULL,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE scp.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scp.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE scp.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scp.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE scp.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scp.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE scp.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scp.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE scp.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scp.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE scp.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scp.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE scp.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scp.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA scscf;
CREATE TABLE scscf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    advertised_ipv4 text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    told_parameters_set boolean NOT NULL DEFAULT false,
    self_base_url text NOT NULL,
    hss_base_url text NOT NULL,
    oauth2_required boolean,
    sip_bind_address text NOT NULL,
    sip_port bigint NOT NULL,
    sip_route_uri text NOT NULL,
    sip_trusted_networks_set boolean NOT NULL DEFAULT false,
    sip_worker_threads bigint NOT NULL,
    sip_max_pending_requests bigint NOT NULL,
    sip_max_transactions bigint NOT NULL,
    max_dialogs bigint NOT NULL,
    icscfs_set boolean NOT NULL DEFAULT false,
    server_name text NOT NULL,
    home_network text NOT NULL,
    min_expires_seconds bigint NOT NULL,
    max_expires_seconds bigint NOT NULL,
    max_registered_users bigint NOT NULL,
    max_reg_event_subscriptions_per_user bigint NOT NULL,
    as_answer_timeout_ms bigint NOT NULL,
    shared_ifc_sets_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE scscf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scscf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE scscf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scscf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE scscf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scscf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE scscf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scscf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE scscf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scscf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE scscf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scscf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE scscf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scscf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE scscf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scscf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE scscf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scscf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE scscf.sip_trusted_networks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scscf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE scscf.icscfs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scscf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE scscf.shared_ifc_sets (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scscf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    id_ bigint NOT NULL,
    ifcs_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE scscf.ifcs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scscf.shared_ifc_sets(id) ON DELETE CASCADE,
    position integer NOT NULL,
    priority bigint NOT NULL,
    trigger_set boolean NOT NULL DEFAULT false,
    app_server_set boolean NOT NULL DEFAULT false,
    app_server_as_uri text,
    app_server_session_continue boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE scscf.trigger (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scscf.ifcs(id) ON DELETE CASCADE,
    condition_type text NOT NULL CHECK (condition_type IN ('CNF', 'DNF')),
    spt_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE scscf.spt (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scscf.trigger(id) ON DELETE CASCADE,
    position integer NOT NULL,
    condition_negated boolean NOT NULL,
    spt_group_set boolean NOT NULL DEFAULT false,
    sip_method text,
    reg_type_set boolean NOT NULL DEFAULT false,
    request_uri text,
    session_case text CHECK (session_case IN ('ORIGINATING_REGISTERED', 'ORIGINATING_UNREGISTERED', 'ORIGINATING_CDIV', 'TERMINATING_REGISTERED', 'TERMINATING_UNREGISTERED')),
    sip_header_set boolean NOT NULL DEFAULT false,
    sip_header_header text,
    sip_header_content text,
    session_description_set boolean NOT NULL DEFAULT false,
    session_description_line text,
    session_description_content text,
    UNIQUE (parent_id, position)
);
CREATE TABLE scscf.spt_group (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scscf.spt(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE scscf.reg_type (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES scscf.spt(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('INITIAL_REGISTRATION', 'RE_REGISTRATION', 'DE_REGISTRATION')),
    UNIQUE (parent_id, position)
);

CREATE SCHEMA sepp;
CREATE TABLE sepp.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    n32_port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    advertised_ipv4 text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    fqdn text NOT NULL,
    cert_path text,
    key_path text,
    trust_anchors_set boolean NOT NULL DEFAULT false,
    mcc text NOT NULL,
    mnc text NOT NULL,
    allowed_purposes_set boolean NOT NULL DEFAULT false,
    security_capabilities_set boolean NOT NULL DEFAULT false,
    protection_policy_set boolean NOT NULL DEFAULT false,
    handshake_retry_seconds bigint,
    telescopic_table_max bigint,
    topology_key_file text,
    internal_domains_set boolean NOT NULL DEFAULT false,
    partner_requests_per_second bigint,
    peers_set boolean NOT NULL DEFAULT false,
    local_nf_routes_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE sepp.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE sepp.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.trust_anchors (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    roots_set boolean NOT NULL DEFAULT false,
    plmns_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.roots (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.trust_anchors(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.plmns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.trust_anchors(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.allowed_purposes (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.security_capabilities (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.protection_policy (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.setting(id) ON DELETE CASCADE,
    api_ie_mapping_list_set boolean NOT NULL DEFAULT false,
    data_type_enc_policy_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE sepp.api_ie_mapping (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.protection_policy(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_signature text,
    api_signature_object_set boolean NOT NULL DEFAULT false,
    api_signature_object_callback_type text,
    api_method text NOT NULL,
    ie_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.ie (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.api_ie_mapping(id) ON DELETE CASCADE,
    position integer NOT NULL,
    ie_loc text NOT NULL,
    ie_type text NOT NULL,
    req_ie text,
    rsp_ie text,
    is_modifiable boolean,
    is_modifiable_by_ipx_set boolean NOT NULL DEFAULT false,
    ancestor_ie text,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.is_modifiable_by_ipx (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.ie(id) ON DELETE CASCADE,
    key text NOT NULL,
    value boolean NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE sepp.data_type_enc_policy (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.protection_policy(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.internal_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.peers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    fqdn text NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    n32_api_root text NOT NULL,
    initiate boolean,
    allowed_services_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.allowed_services (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.peers(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.local_nf_routes (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);

CREATE SCHEMA smf;
CREATE TABLE smf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    redis_user text,
    redis_password_file text,
    port bigint NOT NULL,
    upf_pfcp_port bigint NOT NULL,
    upf_heartbeat_seconds bigint,
    require_upf boolean,
    redis_url text,
    redis_mode text CHECK (redis_mode IN ('single', 'cluster')),
    redis_pool_size bigint,
    state_name text,
    pfcp_bind_address text NOT NULL,
    pfcp_bind_port bigint NOT NULL,
    pfcp_advertised_ipv4 text NOT NULL,
    sbi_bind_address text NOT NULL,
    advertised_ipv4 text NOT NULL,
    metrics_bind_address text NOT NULL,
    partner_networks_set boolean NOT NULL DEFAULT false,
    sepp_base_url text,
    inter_plmn_api_root text,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    told_parameters_set boolean NOT NULL DEFAULT false,
    scp_base_url text,
    sbi_alternatives_set boolean NOT NULL DEFAULT false,
    self_base_url text NOT NULL,
    pcf_base_url text NOT NULL,
    nsacf_base_url text NOT NULL,
    amf_base_url text NOT NULL,
    chf_base_url text NOT NULL,
    udm_base_url text NOT NULL,
    session_admission text CHECK (session_admission IN ('subscription', 'all')),
    up_security_set boolean NOT NULL DEFAULT false,
    qos_mon_interval_seconds bigint,
    charging_update_workers bigint,
    charging_update_queue_bound bigint,
    charging_enabled boolean,
    charging_update_retries bigint,
    charging_retry_seconds bigint,
    quota_threshold_percent bigint,
    no_grant_report_octets bigint,
    no_grant_report_seconds bigint,
    no_quota_retry_seconds bigint,
    usage_reporting_mode text,
    dl_report_workers bigint,
    dl_report_queue_bound bigint,
    usage_inactivity_detection_time_s bigint,
    home_plmns_set boolean NOT NULL DEFAULT false,
    served_slices_set boolean NOT NULL DEFAULT false,
    served_tais_set boolean NOT NULL DEFAULT false,
    ue_ipv4_pools_set boolean NOT NULL DEFAULT false,
    ue_ipv6_prefix_pools_set boolean NOT NULL DEFAULT false,
    vn_groups_set boolean NOT NULL DEFAULT false,
    congestion_control_set boolean NOT NULL DEFAULT false,
    handover_set boolean NOT NULL DEFAULT false,
    handover_indirect_forwarding boolean,
    handover_forwarding_release_milliseconds bigint,
    n4u_set boolean NOT NULL DEFAULT false,
    n4u_bind_address text,
    n4u_advertised_ipv4 text,
    n4u_link_mtu bigint,
    n4u_advertisement_interval_seconds bigint,
    pcscf_set boolean NOT NULL DEFAULT false,
    dns_set boolean NOT NULL DEFAULT false,
    nef_base_url text NOT NULL,
    uas_set boolean NOT NULL DEFAULT false,
    edge_discovery_set boolean NOT NULL DEFAULT false,
    li_poi_set boolean NOT NULL DEFAULT false,
    oauth2_required boolean,
    charging_facts_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE smf.partner_networks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_set boolean NOT NULL DEFAULT false,
    plmn_mcc text,
    plmn_mnc text,
    chf_api_root text,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE smf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE smf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.up_security (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnn text,
    integrity text NOT NULL CHECK (integrity IN ('REQUIRED', 'PREFERRED', 'NOT_NEEDED')),
    confidentiality text NOT NULL CHECK (confidentiality IN ('REQUIRED', 'PREFERRED', 'NOT_NEEDED')),
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.home_plmns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.served_slices (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    s_nssai_set boolean NOT NULL DEFAULT false,
    s_nssai_sst bigint,
    s_nssai_sd text,
    dnns_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.dnns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.served_slices(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.served_tais (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    tac text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.ue_ipv4_pools (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE smf.ue_ipv6_prefix_pools (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE smf.vn_groups (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    network_instance text NOT NULL,
    dnn text NOT NULL,
    snssai_set boolean NOT NULL DEFAULT false,
    snssai_sst bigint,
    snssai_sd text,
    n6 boolean NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.congestion_control (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnn text,
    snssai_set boolean NOT NULL DEFAULT false,
    snssai_sst bigint,
    snssai_sd text,
    sessions_per_minute bigint NOT NULL,
    back_off_seconds_set boolean NOT NULL DEFAULT false,
    back_off_seconds_from_ bigint,
    back_off_seconds_to_ bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.pcscf (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    dnn text,
    ipv4_addresses_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE smf.ipv4_addresses (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.pcscf(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.dns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE smf.value (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.dns(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.uas (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    services_set boolean NOT NULL DEFAULT false,
    timeout_ms bigint,
    t3594_ms bigint,
    UNIQUE (parent_id)
);
CREATE TABLE smf.services (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.uas(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnn text NOT NULL,
    snssai_set boolean NOT NULL DEFAULT false,
    snssai_sst bigint,
    snssai_sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.edge_discovery (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    easdf_base_url text,
    dnns_set boolean NOT NULL DEFAULT false,
    sites_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE smf.edge_discovery_dnns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.edge_discovery(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.sites (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.edge_discovery(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnai text NOT NULL,
    domains_set boolean NOT NULL DEFAULT false,
    servers_set boolean NOT NULL DEFAULT false,
    dns_servers_set boolean NOT NULL DEFAULT false,
    client_subnet text,
    rating_group bigint NOT NULL,
    five_qi bigint,
    priority_level bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.sites(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.servers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.sites(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.dns_servers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.sites(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.li_poi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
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
    cc_tf_set boolean NOT NULL DEFAULT false,
    cc_tf_enabled boolean,
    cc_tf_tf_identifier text,
    cc_tf_upf_ne_identifier text,
    cc_tf_upf_x1_url text,
    UNIQUE (parent_id)
);
CREATE TABLE smf.charging_facts (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    chf_base_url text,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    UNIQUE (parent_id)
);

CREATE SCHEMA smsc;
CREATE TABLE smsc.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    advertised_ipv4 text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    told_parameters_set boolean NOT NULL DEFAULT false,
    self_base_url text NOT NULL,
    udm_base_url text NOT NULL,
    smsf_base_url text NOT NULL,
    database_url text NOT NULL,
    db_pool_size bigint NOT NULL,
    sc_address text NOT NULL,
    operator_messages_set boolean NOT NULL DEFAULT false,
    operator_messages_enabled boolean,
    operator_messages_number text,
    operator_messages_answers_url text,
    delivery_set boolean NOT NULL DEFAULT false,
    validity_set boolean NOT NULL DEFAULT false,
    validity_default_seconds bigint,
    validity_max_seconds bigint,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE smsc.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsc.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE smsc.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsc.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE smsc.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsc.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smsc.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsc.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE smsc.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsc.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE smsc.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsc.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smsc.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsc.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smsc.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsc.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE smsc.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsc.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE smsc.delivery (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsc.setting(id) ON DELETE CASCADE,
    workers bigint,
    poll_interval_ms bigint,
    lease_seconds bigint,
    retry_seconds bigint,
    transient_retry_seconds bigint,
    retention_seconds bigint,
    UNIQUE (parent_id)
);

CREATE SCHEMA smsf;
CREATE TABLE smsf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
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
    self_base_url text,
    amf_base_url text NOT NULL,
    udm_base_url text NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    udm_registration_enabled boolean,
    allow_without_sms_subscription_data boolean,
    sms_charging_set boolean NOT NULL DEFAULT false,
    charging_facts_set boolean NOT NULL DEFAULT false,
    mo_sms_set boolean NOT NULL DEFAULT false,
    mt_sms_set boolean NOT NULL DEFAULT false,
    mt_sms_tr1n_seconds numeric,
    mt_sms_max_concurrent bigint,
    mt_sms_late_after_seconds bigint,
    li_poi_set boolean NOT NULL DEFAULT false,
    oauth2_required boolean,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE smsf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE smsf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE smsf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smsf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE smsf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE smsf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smsf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smsf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE smsf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE smsf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE smsf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smsf.sms_charging (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    chf_base_url text NOT NULL,
    mode text NOT NULL CHECK (mode IN ('ECUR', 'IEC', 'PEC')),
    charge_mo boolean,
    charge_mt boolean,
    continue_on_chf_failure boolean,
    refused_rp_cause bigint,
    chf_failure_rp_cause bigint,
    timeout_ms bigint,
    report_attempts bigint,
    retry_interval_ms bigint,
    retry_later_ms bigint,
    spool_dir text,
    workers bigint,
    max_queued bigint,
    UNIQUE (parent_id)
);
CREATE TABLE smsf.charging_facts (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    chf_base_url text,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    UNIQUE (parent_id)
);
CREATE TABLE smsf.mo_sms (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsf.setting(id) ON DELETE CASCADE,
    no_iwmsc_rp_cause bigint,
    no_iwmsc_tp_failure_cause bigint,
    iwmsc_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE smsf.iwmsc (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsf.mo_sms(id) ON DELETE CASCADE,
    enabled boolean,
    base_url text,
    discovery_cache_seconds bigint,
    workers bigint,
    max_queued bigint,
    UNIQUE (parent_id)
);
CREATE TABLE smsf.li_poi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smsf.setting(id) ON DELETE CASCADE,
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

CREATE SCHEMA subscriber_management;
CREATE TABLE subscriber_management.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    self_base_url text NOT NULL,
    database_url text NOT NULL,
    max_tps numeric,
    tps_burst numeric
);

CREATE SCHEMA tngf;
CREATE TABLE tngf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    metrics_bind_address text,
    tngf_id bigint,
    node_name text,
    mcc text,
    mnc text,
    amf_hosts_set boolean NOT NULL DEFAULT false,
    amf_port bigint,
    amf_reconnect_seconds bigint,
    supported_areas_set boolean NOT NULL DEFAULT false,
    ike_address text,
    ike_identity text,
    ike_algorithms_set boolean NOT NULL DEFAULT false,
    esp_algorithms_set boolean NOT NULL DEFAULT false,
    narrow_traffic_selectors boolean,
    gre_protocol_type boolean,
    radius_bind_address text,
    radius_port bigint,
    access_points_set boolean NOT NULL DEFAULT false,
    inner_network text,
    inner_interface text,
    nas_tcp_port bigint,
    n3_address text,
    receive_buffer_kilobytes bigint,
    max_phones bigint,
    cookie_threshold bigint,
    retransmit_ms bigint,
    retransmissions bigint,
    establishment_seconds bigint,
    liveness_seconds bigint
);
CREATE TABLE tngf.amf_hosts (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE tngf.supported_areas (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    tac text,
    slices_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE tngf.slices (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.supported_areas(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE tngf.ike_algorithms (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.setting(id) ON DELETE CASCADE,
    encryption_set boolean NOT NULL DEFAULT false,
    integrity_set boolean NOT NULL DEFAULT false,
    prf_set boolean NOT NULL DEFAULT false,
    groups_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE tngf.encryption (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.ike_algorithms(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE tngf.integrity (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.ike_algorithms(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE tngf.prf (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.ike_algorithms(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE tngf.groups (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.ike_algorithms(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE tngf.esp_algorithms (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.setting(id) ON DELETE CASCADE,
    encryption_set boolean NOT NULL DEFAULT false,
    integrity_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE tngf.esp_algorithms_encryption (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.esp_algorithms(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE tngf.esp_algorithms_integrity (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.esp_algorithms(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE tngf.access_points (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    address text,
    secret_path text,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA tsctsf;
CREATE TABLE tsctsf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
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
    udm_base_url text NOT NULL,
    bsf_base_url text NOT NULL,
    self_base_url text NOT NULL,
    time_distribution_set boolean NOT NULL DEFAULT false,
    oauth2_required boolean,
    charging_facts_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE tsctsf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tsctsf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE tsctsf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tsctsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE tsctsf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tsctsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE tsctsf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tsctsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE tsctsf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tsctsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE tsctsf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tsctsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE tsctsf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tsctsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE tsctsf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tsctsf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE tsctsf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tsctsf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE tsctsf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tsctsf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE tsctsf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tsctsf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE tsctsf.time_distribution (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tsctsf.setting(id) ON DELETE CASCADE,
    default_error_budget_ns bigint NOT NULL,
    serving_plmn_set boolean NOT NULL DEFAULT false,
    serving_plmn_mcc text,
    serving_plmn_mnc text,
    refresh_seconds bigint NOT NULL,
    max_configurations bigint NOT NULL,
    UNIQUE (parent_id)
);
CREATE TABLE tsctsf.charging_facts (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tsctsf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    chf_base_url text,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    UNIQUE (parent_id)
);

CREATE SCHEMA uae;
CREATE TABLE uae.setting (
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
    nef_base_url text NOT NULL,
    self_base_url text NOT NULL,
    oauth2_required boolean NOT NULL,
    redis_url text,
    redis_mode text CHECK (redis_mode IN ('single', 'cluster')),
    redis_pool_size bigint,
    state_name text,
    max_subscriptions bigint NOT NULL,
    max_uavs_per_subscription bigint NOT NULL,
    consumers_set boolean NOT NULL DEFAULT false,
    uav_ids_set boolean NOT NULL DEFAULT false,
    uas_groups_set boolean NOT NULL DEFAULT false,
    cells_set boolean NOT NULL DEFAULT false,
    flight_routes_set boolean NOT NULL DEFAULT false,
    arrival_range_metres bigint NOT NULL,
    drone_link_set boolean NOT NULL DEFAULT false,
    drone_messages_set boolean NOT NULL DEFAULT false,
    exposure_charging_set boolean NOT NULL DEFAULT false,
    capif_set boolean NOT NULL DEFAULT false,
    charging_facts_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE uae.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE uae.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE uae.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.consumers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.uav_ids (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE uae.uas_groups (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE uae.value (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.uas_groups(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.cells (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    nr_cell_id text NOT NULL,
    latitude numeric NOT NULL,
    longitude numeric NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.flight_routes (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
    step_metres numeric NOT NULL,
    detour_metres numeric NOT NULL,
    longest_flight_metres numeric NOT NULL,
    top_speed_metres_per_second numeric NOT NULL,
    closed_areas_set boolean NOT NULL DEFAULT false,
    coverage_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE uae.closed_areas (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.flight_routes(id) ON DELETE CASCADE,
    position integer NOT NULL,
    latitude numeric NOT NULL,
    longitude numeric NOT NULL,
    radius_metres numeric NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.coverage (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.flight_routes(id) ON DELETE CASCADE,
    position integer NOT NULL,
    latitude numeric NOT NULL,
    longitude numeric NOT NULL,
    radius_metres numeric NOT NULL,
    nr_rsrp bigint,
    nr_rsrq bigint,
    packet_loss_rate bigint,
    availability_percent bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.drone_link (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
    enabled boolean,
    bind_address text,
    port bigint,
    threads bigint,
    max_connections bigint,
    fqdn text,
    aanf_base_url text,
    context_seconds bigint,
    timeout_ms bigint,
    max_drones bigint,
    registration_max_lifetime_seconds bigint,
    UNIQUE (parent_id)
);
CREATE TABLE uae.drone_messages (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
    port bigint,
    timeout_ms bigint,
    at_a_time bigint,
    direct_c2_range_metres bigint,
    follow_registered_drones boolean,
    UNIQUE (parent_id)
);
CREATE TABLE uae.exposure_charging (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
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
CREATE TABLE uae.apis (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.exposure_charging(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.charge (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.exposure_charging(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('INVOCATION', 'NOTIFICATION')),
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.only_results (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.exposure_charging(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.rating_groups (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.exposure_charging(id) ON DELETE CASCADE,
    key text NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE uae.capif (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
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
CREATE TABLE uae.capif_apis (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.capif(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.resource_owner_apis (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.capif(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.categories (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.capif(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE uae.share_with (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.capif(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.charging_facts (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
    enabled boolean,
    chf_base_url text,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    UNIQUE (parent_id)
);

CREATE SCHEMA ucmf;
CREATE TABLE ucmf.setting (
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
    redis_url text,
    redis_mode text CHECK (redis_mode IN ('single', 'cluster')),
    redis_pool_size bigint,
    state_name text,
    version_id bigint NOT NULL,
    both_formats_required boolean NOT NULL,
    manufacturer_operation_tacs_set boolean NOT NULL DEFAULT false,
    max_entries bigint NOT NULL,
    max_subscriptions bigint NOT NULL,
    subscription_max_lifetime_seconds bigint NOT NULL,
    oauth2_required boolean NOT NULL,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE ucmf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ucmf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE ucmf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ucmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE ucmf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ucmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ucmf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ucmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE ucmf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ucmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE ucmf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ucmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ucmf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ucmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ucmf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ucmf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE ucmf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ucmf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE ucmf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ucmf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE ucmf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ucmf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE ucmf.manufacturer_operation_tacs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES ucmf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA udm;
CREATE TABLE udm.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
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
    amf_deregistration_notice_set boolean NOT NULL DEFAULT false,
    vlr_peer_address text NOT NULL,
    vlr_peer_port bigint NOT NULL,
    map_server_port bigint NOT NULL,
    hlr_number text NOT NULL,
    li_poi_set boolean NOT NULL DEFAULT false,
    aaa_realms_set boolean NOT NULL DEFAULT false,
    suci_set boolean NOT NULL DEFAULT false,
    home_plmns_set boolean NOT NULL DEFAULT false,
    sim_key_file text,
    oauth2_required boolean,
    store_max_entries bigint NOT NULL,
    store_max_entries_per_consumer bigint NOT NULL,
    subscription_max_lifetime_seconds bigint NOT NULL,
    store_sweep_interval_seconds bigint NOT NULL,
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

CREATE SCHEMA udr;
CREATE TABLE udr.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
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
    database_url text NOT NULL,
    db_pool_size bigint,
    test_data boolean,
    oam_provisioning_allowed_clients_set boolean NOT NULL DEFAULT false,
    sim_key_file text,
    oauth2_required boolean,
    store_max_entries bigint NOT NULL,
    store_max_entries_per_consumer bigint NOT NULL,
    subscription_max_lifetime_seconds bigint NOT NULL,
    store_sweep_interval_seconds bigint NOT NULL,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE udr.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udr.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE udr.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udr.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE udr.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udr.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE udr.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udr.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE udr.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udr.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE udr.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udr.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE udr.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udr.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE udr.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udr.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE udr.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udr.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE udr.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udr.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE udr.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udr.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE udr.oam_provisioning_allowed_clients (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udr.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA udsf;
CREATE TABLE udsf.setting (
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
    nrf_heartbeat_seconds bigint NOT NULL,
    redis_url text NOT NULL,
    redis_pool_size bigint NOT NULL,
    redis_mode text,
    storages_set boolean NOT NULL DEFAULT false,
    expiry_sweep_interval_ms bigint NOT NULL,
    max_record_ttl_seconds bigint NOT NULL,
    max_subscription_seconds bigint NOT NULL,
    cache_max_age_seconds bigint NOT NULL,
    oauth2_required boolean NOT NULL,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE udsf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udsf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE udsf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE udsf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE udsf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE udsf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE udsf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE udsf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udsf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE udsf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udsf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE udsf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udsf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE udsf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udsf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE udsf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udsf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE udsf.storages (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udsf.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE udsf.value (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES udsf.storages(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA upf;
CREATE TABLE upf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    pfcp_bind_port bigint NOT NULL,
    pfcp_bind_address text NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    told_parameters_set boolean NOT NULL DEFAULT false,
    nf_instance_id text,
    advertised_ipv4 text NOT NULL,
    priority bigint,
    served_slices_set boolean NOT NULL DEFAULT false,
    served_tais_set boolean NOT NULL DEFAULT false,
    usage_reporting_mode text,
    n6_set boolean NOT NULL DEFAULT false,
    n3_bind_address text,
    n3_receive_buffer_kilobytes bigint,
    report_retry_seconds bigint,
    report_retries bigint,
    dl_buffering_set boolean NOT NULL DEFAULT false,
    dl_buffering_packets_per_session bigint,
    dl_buffering_total_megabytes bigint,
    dl_buffering_max_age_seconds bigint,
    dl_buffering_report_again_seconds bigint,
    vn_max_remote_members bigint,
    li_poi_set boolean NOT NULL DEFAULT false,
    oauth2_required boolean,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE upf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE upf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE upf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE upf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE upf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE upf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE upf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE upf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE upf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE upf.served_slices (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    s_nssai_set boolean NOT NULL DEFAULT false,
    s_nssai_sst bigint,
    s_nssai_sd text,
    dnns_set boolean NOT NULL DEFAULT false,
    dnais_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE upf.dnns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.served_slices(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE upf.dnais (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.served_slices(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE upf.served_tais (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    tac text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE upf.n6 (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.setting(id) ON DELETE CASCADE,
    mtu bigint,
    ue_pools_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE upf.ue_pools (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.n6(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE upf.li_poi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    x1_bind_address text,
    x1_port bigint,
    ne_identifier text,
    network_function_id text,
    interception_point_id text,
    mdf3_host text,
    mdf3_port bigint,
    mdf3_sni text,
    x1_keepalive_p1_seconds bigint,
    x1_keepalive_p2_seconds bigint,
    x1_keepalive_p3_seconds bigint,
    x1_allow_deactivate_all boolean,
    UNIQUE (parent_id)
);

CREATE SCHEMA vae;
CREATE TABLE vae.setting (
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
    nef_base_url text NOT NULL,
    self_base_url text NOT NULL,
    oauth2_required boolean NOT NULL,
    redis_url text,
    redis_mode text CHECK (redis_mode IN ('single', 'cluster')),
    redis_pool_size bigint,
    state_name text,
    max_subscriptions bigint NOT NULL,
    consumers_set boolean NOT NULL DEFAULT false,
    v2x_ues_set boolean NOT NULL DEFAULT false,
    service_areas_set boolean NOT NULL DEFAULT false,
    cells_set boolean NOT NULL DEFAULT false,
    v2x_groups_set boolean NOT NULL DEFAULT false,
    v2x_service_addresses_set boolean NOT NULL DEFAULT false,
    vehicle_link_set boolean NOT NULL DEFAULT false,
    vehicle_messages_set boolean NOT NULL DEFAULT false,
    vehicle_messages_port bigint,
    vehicle_messages_timeout_ms bigint,
    vehicle_messages_at_a_time bigint,
    vehicle_messages_report_seconds bigint,
    layer2_groups_set boolean NOT NULL DEFAULT false,
    layer2_groups_first bigint,
    layer2_groups_last bigint,
    pc5_parameters_set boolean NOT NULL DEFAULT false,
    service_levels_set boolean NOT NULL DEFAULT false,
    service_levels_high text,
    service_levels_medium text,
    service_levels_low text,
    qos_allocation_seconds bigint,
    levels_of_automation_set boolean NOT NULL DEFAULT false,
    levels_of_automation_qos_guaranteed text,
    levels_of_automation_qos_not_guaranteed text,
    exposure_charging_set boolean NOT NULL DEFAULT false,
    capif_set boolean NOT NULL DEFAULT false,
    charging_facts_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE vae.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE vae.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE vae.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.consumers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.v2x_ues (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE vae.service_areas (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE vae.value (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.service_areas(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.cells (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    nr_cell_id text NOT NULL,
    latitude numeric NOT NULL,
    longitude numeric NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.v2x_groups (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE vae.v2x_groups_value (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.v2x_groups(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.v2x_service_addresses (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE vae.vehicle_link (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    enabled boolean,
    bind_address text,
    port bigint,
    threads bigint,
    max_connections bigint,
    fqdn text,
    aanf_base_url text,
    context_seconds bigint,
    timeout_ms bigint,
    max_vehicles bigint,
    registration_lifetime_seconds bigint,
    UNIQUE (parent_id)
);
CREATE TABLE vae.pc5_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    plmns_set boolean NOT NULL DEFAULT false,
    layer2_ids_set boolean NOT NULL DEFAULT false,
    radio_parameters_set boolean NOT NULL DEFAULT false,
    area_set boolean NOT NULL DEFAULT false,
    authorized_when_not_served boolean NOT NULL,
    provisioning_policies text,
    valid_hours bigint NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE vae.plmns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.pc5_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.layer2_ids (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.pc5_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.radio_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.pc5_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.area (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.pc5_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    latitude numeric NOT NULL,
    longitude numeric NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.exposure_charging (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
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
CREATE TABLE vae.apis (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.exposure_charging(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.charge (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.exposure_charging(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('INVOCATION', 'NOTIFICATION')),
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.only_results (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.exposure_charging(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.rating_groups (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.exposure_charging(id) ON DELETE CASCADE,
    key text NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE vae.capif (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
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
CREATE TABLE vae.capif_apis (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.capif(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.resource_owner_apis (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.capif(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.categories (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.capif(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE vae.share_with (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.capif(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.charging_facts (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    enabled boolean,
    chf_base_url text,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    UNIQUE (parent_id)
);
