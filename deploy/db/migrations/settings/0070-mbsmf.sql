-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA mbsmf;
CREATE TABLE mbsmf.setting (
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
    oauth2_required boolean NOT NULL,
    redis_url text,
    redis_mode text CHECK (redis_mode IN ('single', 'cluster')),
    redis_pool_size bigint,
    state_name text,
    tmgi_ranges_set boolean NOT NULL DEFAULT false,
    nid text NOT NULL,
    tmgi_lifetime_seconds bigint,
    max_tmgis bigint,
    max_tmgis_per_consumer bigint,
    service_areas_set boolean NOT NULL DEFAULT false,
    policy_control text NOT NULL CHECK (policy_control IN ('pcf', 'own')),
    mbs_qualities_set boolean NOT NULL DEFAULT false,
    mbs_session_max_mbit_per_s numeric,
    frequency_selection_areas_set boolean NOT NULL DEFAULT false,
    default_snssai_set boolean NOT NULL DEFAULT false,
    default_snssai_sst bigint,
    default_snssai_sd text,
    default_five_qi bigint,
    default_priority bigint,
    broadcast_response_seconds bigint,
    broadcast_retry_seconds bigint,
    mbs_charging_set boolean NOT NULL DEFAULT false,
    mbs_user_plane_set boolean NOT NULL DEFAULT false,
    max_sessions bigint,
    max_subscriptions bigint,
    max_subscription_seconds bigint,
    max_waiting_notifications bigint,
    notification_retry_ms bigint,
    sweep_interval_ms bigint,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE mbsmf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mbsmf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE mbsmf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mbsmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE mbsmf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mbsmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE mbsmf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mbsmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE mbsmf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mbsmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE mbsmf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mbsmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE mbsmf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mbsmf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE mbsmf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mbsmf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE mbsmf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mbsmf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE mbsmf.tmgi_ranges (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mbsmf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    first_service_id text NOT NULL,
    last_service_id text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE mbsmf.service_areas (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mbsmf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    tac text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE mbsmf.mbs_qualities (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mbsmf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    name text NOT NULL,
    media_types_set boolean NOT NULL DEFAULT false,
    five_qi bigint NOT NULL,
    priority bigint NOT NULL,
    guaranteed_mbit_per_s numeric NOT NULL,
    max_mbit_per_s numeric NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE mbsmf.media_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mbsmf.mbs_qualities(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('AUDIO', 'VIDEO', 'DATA', 'APPLICATION', 'CONTROL', 'TEXT', 'MESSAGE', 'OTHER')),
    UNIQUE (parent_id, position)
);
CREATE TABLE mbsmf.frequency_selection_areas (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mbsmf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    fsa_id text NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    tac text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE mbsmf.mbs_charging (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mbsmf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    chf_base_url text,
    rating_group bigint,
    default_payer text,
    no_answer text CHECK (no_answer IN ('allow', 'reject')),
    ask_at_percent bigint,
    UNIQUE (parent_id)
);
CREATE TABLE mbsmf.mbs_user_plane (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mbsmf.setting(id) ON DELETE CASCADE,
    upf_address text,
    upf_pfcp_port bigint,
    pfcp_bind_address text,
    pfcp_bind_port bigint,
    check_seconds bigint,
    count_seconds bigint,
    UNIQUE (parent_id)
);
