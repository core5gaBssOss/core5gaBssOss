-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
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
