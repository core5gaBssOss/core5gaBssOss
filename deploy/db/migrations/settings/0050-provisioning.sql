-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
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
    db_pool_size bigint NOT NULL,
    product_end_check_seconds bigint NOT NULL,
    product_catalog_base_url text NOT NULL,
    product_catalog_keep_seconds bigint NOT NULL,
    subscriber_management_base_url text NOT NULL,
    balance_management_base_url text NOT NULL,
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
