-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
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
