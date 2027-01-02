-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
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
    caller_cards boolean NOT NULL,
    caller_cards_from_phones boolean NOT NULL,
    caller_card_refresh_seconds bigint NOT NULL,
    dcsf_notification_uri text NOT NULL,
    dcsf_answer_time_ms bigint NOT NULL,
    mf_base_url text NOT NULL,
    max_network_sessions bigint NOT NULL,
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
