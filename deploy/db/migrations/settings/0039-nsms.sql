-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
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
